#!/usr/bin/env python3
"""Costruisce il modello dei suoni per la scheda (lo esegue la CI).

YAMNet (Apache 2.0, tensorflow/models) senza il front-end audio: ingresso 96x64 log-mel,
uscita gli embedding (1024), quantizzato int8 per TFLite Micro. Prima della quantizzazione i
canali di ogni attivazione vengono equalizzati (cle.py): senza, gli ultimi strati in int8
perdono quasi tutto (su ESC-50 il gruppo coincideva con l'originale solo nel 15% dei casi). L'ultimo strato (1024 -> 521)
lo calcola la scheda in C con pesi int8 per classe: le probabilita' restano precise (in int8
uscivano a gradini). La quantizzazione e' tarata su ESC-50 (suoni ambientali veri); un pezzo
di ESC-50 non usato per la taratura serve a confrontare il modello int8 con l'originale.

  python3 tools/yamnet/build_model.py <cartella di lavoro> <cartella di uscita>

Scrive blackbox-model.bin (intestazione 4096 byte + .tflite + ultimo strato) e model.json.
"""
import csv, glob, hashlib, io, json, os, re, struct, sys, urllib.request, zipfile
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)
from groups import class_groups
from cle import equalize

YAMNET_SRC = "https://raw.githubusercontent.com/tensorflow/models/master/research/audioset/yamnet/"
WEIGHTS = "https://storage.googleapis.com/audioset/yamnet.h5"
SAMPLES = ["https://storage.googleapis.com/audioset/speech_whistling2.wav",
           "https://storage.googleapis.com/audioset/miaow_16k.wav"]
ESC50 = "https://codeload.github.com/karolpiczak/ESC-50/zip/refs/heads/master"
HEADER = 4096


def fetch(url, path):
    if not os.path.exists(path):
        print("scarico", url)
        urllib.request.urlretrieve(url, path)
    return path


def model_version():
    h = open(os.path.join(REPO, "ScatolaNera", "sound.h")).read()
    return int(re.search(r"#define\s+MODEL_VER\s+(\d+)", h).group(1))


def main():
    work, out = sys.argv[1], sys.argv[2]
    os.makedirs(work, exist_ok=True)
    os.makedirs(out, exist_ok=True)
    for f in ["yamnet.py", "params.py", "features.py", "yamnet_class_map.csv"]:
        fetch(YAMNET_SRC + f, os.path.join(work, f))
    fetch(WEIGHTS, os.path.join(work, "yamnet.h5"))
    sys.path.insert(0, work)
    os.environ.setdefault("TF_CPP_MIN_LOG_LEVEL", "3")
    import tensorflow as tf
    import tf_keras
    from scipy.io import wavfile
    from scipy.signal import resample_poly
    import params as yparams, yamnet as ymodel, features as yfeat
    p = yparams.Params()
    names = [r[2] for r in list(csv.reader(open(os.path.join(work, "yamnet_class_map.csv"))))[1:]]
    groups = class_groups()

    # modello originale e modello fino agli embedding, con gli stessi pesi
    frames = ymodel.yamnet_frames_model(p)
    frames.load_weights(os.path.join(work, "yamnet.h5"))
    inp = tf_keras.layers.Input(shape=(p.patch_frames, p.patch_bands), batch_size=1)
    pred, emb = ymodel.yamnet(inp, p)
    full = tf_keras.Model(inp, pred)
    full.set_weights(frames.get_weights())
    core = tf_keras.Model(inp, emb)
    dense = [l for l in full.layers if isinstance(l, tf_keras.layers.Dense)][0]
    W, B = dense.get_weights()                      # (1024, 521), (521,)

    def to16k(path):
        sr, x = wavfile.read(path)
        x = x.astype(np.float32)
        if x.ndim > 1: x = x.mean(axis=1)
        if np.abs(x).max() > 1.5: x /= 32768.0
        if sr != 16000:
            g = np.gcd(sr, 16000)
            x = resample_poly(x, 16000 // g, sr // g).astype(np.float32)
        return np.clip(x, -1, 1)

    def patches(x):
        _, pt = yfeat.waveform_to_log_mel_spectrogram_patches(tf.constant(x), p)
        return pt.numpy()

    # dati: ESC-50 (40 clip per la taratura e 10 per il confronto per ogni classe... qui 8 + 2)
    calib, test = [], []
    try:
        zpath = fetch(ESC50, os.path.join(work, "esc50.zip"))
        z = zipfile.ZipFile(zpath)
        meta = list(csv.DictReader(io.TextIOWrapper(z.open("ESC-50-master/meta/esc50.csv"))))
        byclass = {}
        for m in meta: byclass.setdefault(m["target"], []).append(m["filename"])
        tmp = os.path.join(work, "esc")
        os.makedirs(tmp, exist_ok=True)
        for t, files in sorted(byclass.items()):
            for i, fn in enumerate(sorted(files)[:10]):
                dst = os.path.join(tmp, fn)
                if not os.path.exists(dst):
                    open(dst, "wb").write(z.read("ESC-50-master/audio/" + fn))
                (calib if i < 8 else test).append(dst)
        print("ESC-50: %d clip per la taratura, %d per il confronto" % (len(calib), len(test)))
    except Exception as e:
        print("::warning::ESC-50 non disponibile (%s): taratura solo sui due esempi e rumore" % e)
    smp = [fetch(u, os.path.join(work, os.path.basename(u))) for u in SAMPLES]
    rng = np.random.default_rng(1)
    reps = [patches(to16k(f)) for f in calib + smp]
    for lvl in [0.003, 0.03, 0.3]:          # anche silenzio e rumore, che la scheda sente spesso
        reps.append(patches((lvl * rng.standard_normal(16000 * 3)).astype(np.float32)))
    reps = np.concatenate(reps)
    print("patch di taratura", reps.shape)

    # equalizzazione dei canali (esatta in float: si controlla), poi la quantizzazione
    chk = reps[rng.permutation(len(reps))[:32]]
    before = full.predict(chk, verbose=0)
    W, spread = equalize(full, lambda ns: tf_keras.Model(full.input, [full.get_layer(n).output for n in ns]),
                         reps[rng.permutation(len(reps))[:600]], W, alpha=0.5, smax=8.0)
    dense.set_weights([W, B])
    diff = float(np.abs(full.predict(chk, verbose=0) - before).max())
    print("equalizzazione: escursione max/mediana per strato prima %s; differenza float %.2e" % (
        " ".join("%.0f" % x for _, x in spread), diff))
    assert diff < 1e-3, "l'equalizzazione ha cambiato il modello float"

    conv = tf.lite.TFLiteConverter.from_keras_model(core)
    conv.optimizations = [tf.lite.Optimize.DEFAULT]
    def rep():
        for i in rng.permutation(len(reps))[:600]:
            yield [reps[i:i + 1]]
    conv.representative_dataset = rep
    conv.target_spec.supported_ops = [tf.lite.OpsSet.TFLITE_BUILTINS_INT8]
    conv.inference_input_type = tf.int8
    conv.inference_output_type = tf.int8
    tfl = conv.convert()

    it = tf.lite.Interpreter(model_content=tfl)
    it.allocate_tensors()
    ii, oo = it.get_input_details()[0], it.get_output_details()[0]
    in_s, in_z = ii["quantization"]
    em_s, em_z = oo["quantization"]
    ops = sorted({o["op_name"] for o in it._get_ops_details()} - {"DELEGATE"})
    print("tflite %d byte, operazioni %s, ingresso q=(%g, %d), embedding q=(%g, %d)" % (len(tfl), ops, in_s, in_z, em_s, em_z))

    # ultimo strato: int8 per classe (scala = max |w| / 127), bias in float
    Ws = (np.abs(W).max(axis=0) / 127.0).astype(np.float32)
    Wq = np.clip(np.round(W / Ws), -127, 127).astype(np.int8).T.copy()     # (521, 1024)

    def board_probs(x):
        q = np.clip(np.round(x / in_s + in_z), -128, 127).astype(np.int8)
        it.set_tensor(ii["index"], q[None]); it.invoke()
        e = (it.get_tensor(oo["index"])[0].astype(np.float32) - em_z) * em_s
        return 1 / (1 + np.exp(-np.clip((Wq.astype(np.float32) @ e) * Ws + B, -50, 50)))

    def top_group(pr):
        pr = pr.copy(); pr[np.array(groups) == 0] = 0
        c = int(np.argmax(pr)); return c, groups[c], pr[c]

    agree_c = agree_g = n = 0
    errs = []
    for f in (test or smp):
        pt = patches(to16k(f))
        for k in range(len(pt)):
            ref = full(pt[k:k + 1]).numpy()[0]
            brd = board_probs(pt[k])
            rc, rg, rp = top_group(ref); bc, bg, bp = top_group(brd)
            if rp < 0.2: continue                  # finestre senza un suono chiaro
            n += 1; agree_c += rc == bc; agree_g += rg == bg
            errs.append(float(np.abs(ref - brd).max()))
    report = "confronto int8/originale su %d finestre: classe uguale %.0f%%, gruppo uguale %.0f%%, errore massimo medio %.3f" % (
        n, 100 * agree_c / max(n, 1), 100 * agree_g / max(n, 1), float(np.mean(errs)) if errs else -1)
    print(report)

    # file per la scheda (little endian), vedi ScatolaNera/sound.cpp
    tfl_off = HEADER
    dense_off = (tfl_off + len(tfl) + 15) // 16 * 16
    body = bytearray(tfl) + bytes(dense_off - tfl_off - len(tfl))
    body += Wq.tobytes() + Ws.tobytes() + B.astype(np.float32).tobytes()
    md5 = hashlib.md5(bytes(body)).digest()
    ver = model_version()
    head = struct.pack("<4sIIIIIIIfifi16s", b"BBSM", 1, ver, tfl_off, len(tfl), dense_off,
                       len(names), W.shape[0], float(in_s), int(in_z), float(em_s), int(em_z), md5)
    blob = head + bytes(HEADER - len(head)) + bytes(body)
    open(os.path.join(out, "blackbox-model.bin"), "wb").write(blob)
    info = {"version": ver, "size": len(blob), "md5": hashlib.md5(blob).hexdigest(), "report": report}
    json.dump(info, open(os.path.join(out, "model.json"), "w"))
    print("blackbox-model.bin: %d byte, modello v%d" % (len(blob), ver))


if __name__ == "__main__":
    main()
