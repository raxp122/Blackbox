#!/usr/bin/env python3
"""Genera ScatolaNera/sound_tables.h: tabella mel di YAMNet (identica a
tf.signal.linear_to_mel_weight_matrix), gruppi italiani e nomi delle 521 classi.

  python3 tools/yamnet/gen_tables.py yamnet_class_map.csv

Serve TensorFlow solo per la tabella mel (controllo contro la formula riscritta in numpy).
"""
import csv, os, sys
import numpy as np
sys.path.insert(0, os.path.dirname(__file__))
from groups import GROUPS, class_groups

SR, FFT, BANDS, LO, HI = 16000, 512, 64, 125.0, 7500.0
BINS = FFT // 2 + 1


def mel_matrix():
    # come tf.signal.linear_to_mel_weight_matrix (scala mel HTK, triangoli nello spazio mel)
    mel = lambda f: 1127.0 * np.log1p(f / 700.0)
    freqs = np.linspace(0.0, SR / 2, BINS)[1:]
    bins_mel = mel(freqs)[:, None]
    edges = np.linspace(mel(LO), mel(HI), BANDS + 2)
    lower, center, upper = edges[:-2], edges[1:-1], edges[2:]
    lo = (bins_mel - lower) / (center - lower)
    up = (upper - bins_mel) / (upper - center)
    w = np.maximum(0.0, np.minimum(lo, up))
    return np.pad(w, [[1, 0], [0, 0]])


def main():
    names = [r[2] for r in list(csv.reader(open(sys.argv[1])))[1:]]
    assert len(names) == 521
    w = mel_matrix()
    try:
        import tensorflow as tf
        ref = tf.signal.linear_to_mel_weight_matrix(BANDS, BINS, SR, LO, HI).numpy()
        err = float(np.abs(ref - w).max())
        print("mel: differenza massima da TensorFlow", err)
        assert err < 1e-4
    except ImportError:
        print("TensorFlow assente: tabella mel non confrontata")
    lo_band, w0, w1 = [], [], []
    for k in range(BINS):
        nz = np.nonzero(w[k] > 0)[0]
        assert len(nz) <= 2 and (len(nz) < 2 or nz[1] == nz[0] + 1), (k, nz)
        if len(nz) == 0:
            lo_band.append(255); w0.append(0.0); w1.append(0.0)
        else:
            lo_band.append(int(nz[0])); w0.append(float(w[k, nz[0]]))
            w1.append(float(w[k, nz[0] + 1]) if nz[0] + 1 < BANDS else 0.0)
    grp = class_groups()
    out = os.path.join(os.path.dirname(__file__), "..", "..", "ScatolaNera", "sound_tables.h")
    with open(out, "w") as f:
        f.write("// sound_tables.h - generato da tools/yamnet/gen_tables.py: non modificare a mano.\n")
        f.write("#pragma once\n#include <stdint.h>\n\n")
        f.write("#define MEL_BINS %d\n#define MEL_BANDS %d\n#define SOUND_CLASSES %d\n#define SOUND_GROUPS %d\n\n" % (BINS, BANDS, len(names), len(GROUPS)))
        f.write("// banda mel del bin FFT k (255 = nessuna) e pesi per quella banda e la successiva\n")
        f.write("static const uint8_t MEL_LO[MEL_BINS] = {%s};\n" % ",".join(map(str, lo_band)))
        f.write("static const float MEL_W0[MEL_BINS] = {%s};\n" % ",".join("%.7ff" % x for x in w0))
        f.write("static const float MEL_W1[MEL_BINS] = {%s};\n\n" % ",".join("%.7ff" % x for x in w1))
        f.write("// gruppo di ogni classe (0 = ignorata)\n")
        f.write("static const uint8_t CLASS_GROUP[SOUND_CLASSES] = {%s};\n\n" % ",".join(map(str, grp)))
        f.write("static const char *const GROUP_NAME[SOUND_GROUPS] = {\n%s};\n\n" % "".join('  "%s",\n' % g[0] for g in GROUPS))
        f.write("// nomi AudioSet (inglese), per il log\n")
        f.write("static const char *const CLASS_NAME[SOUND_CLASSES] = {\n%s};\n" % "".join("  %s,\n" % ('"' + n.replace('"', '\\"') + '"') for n in names))
    print("scritto", os.path.normpath(out), "- gruppi", len(GROUPS), "- classi ignorate", grp.count(0))


if __name__ == "__main__":
    main()
