"""Equalizzazione dei canali (cross-layer equalization) per YAMNet prima della quantizzazione.

Negli ultimi strati di YAMNet pochi canali arrivano a 20-40 mentre la mediana resta sotto 0,5:
con una sola scala int8 per tensore quasi tutte le attivazioni diventano 0 e gli embedding
escono sbagliati. ReLU e' omogenea (relu(s*x) = s*relu(x) per s > 0), quindi si puo' scalare
ogni canale di un'attivazione e compensare nello strato che la legge: in float il modello resta
identico, ma i canali hanno escursioni simili e la quantizzazione per tensore funziona.

Ogni conv di YAMNet ha use_bias=False ed e' seguita da BatchNormalization(center=True,
scale=False): y = (x - media) / sqrt(var + eps) + beta. Per moltiplicare il canale c per s:
kernel[..., c] *= s, media[c] *= s, beta[c] *= s (var invariata). Compenso:
  - dopo una depthwise: pointwise successiva, kernel[0, 0, c, :] /= s
  - dopo una conv/pointwise: depthwise successiva, kernel[:, :, c, 0] /= s
  - dopo l'ultima pointwise (embedding): righe dell'ultimo strato denso, W[c, :] /= s
"""
import numpy as np


def _layer_ids(model):
    """[(conv, relu)]: ("layer1/conv", "layer1/relu"), ("layer2/depthwise_conv", ".../relu")..."""
    out = []
    for n in [l.name for l in model.layers]:
        if n.endswith("/relu"):
            b = n[:-len("/relu")]
            out.append((b if "_conv" in b else b + "/conv", n))
    return out


def equalize(model, act_model_fn, calib, dense_w=None, alpha=0.5, smax=16.0, pct=99.9):
    """Scala i canali di ogni attivazione ReLU verso la stessa escursione.

    model: il modello keras completo (i pesi si cambiano sul posto, condivisi con il modello
    degli embedding). act_model_fn(names) -> modello keras che restituisce le uscite di quei
    layer. calib: patch log-mel (N, 96, 64). dense_w: pesi (1024, 521) dell'ultimo strato,
    restituiti compensati. alpha: 1 = escursioni uguali, 0.5 = a meta' strada (i pesi dello
    strato dopo non crescono troppo). Restituisce dense_w e un riassunto."""
    ids = _layer_ids(model)
    blocks = [c for c, _ in ids]
    acts = act_model_fn([r for _, r in ids]).predict(calib, batch_size=50, verbose=0)
    summary = []
    for i, (b, a) in enumerate(zip(blocks, acts)):
        a = a.reshape(-1, a.shape[-1])
        r = np.percentile(a, pct, axis=0)
        r = np.maximum(r, 1e-3 * max(r.max(), 1e-6))
        target = np.median(r)
        s = np.clip((target / r) ** alpha, 1.0 / smax, smax).astype(np.float32)
        conv = model.get_layer(b)
        bn = model.get_layer(b + "/bn")
        k = conv.get_weights()[0]
        if "depthwise" in b:
            k[:, :, :, 0] *= s
        else:
            k[..., :] *= s
        conv.set_weights([k])
        beta, mean, var = bn.get_weights()
        bn.set_weights([beta * s, mean * s, var])
        # compenso nello strato che legge questa attivazione
        if i + 1 < len(blocks):
            nxt = model.get_layer(blocks[i + 1])
            k2 = nxt.get_weights()[0]
            if "depthwise" in blocks[i + 1]:
                k2[:, :, :, 0] /= s
            else:
                k2[0, 0, :, :] /= s[:, None]
            nxt.set_weights([k2])
        elif dense_w is not None:
            dense_w = dense_w / s[:, None]
        summary.append((b, float(r.max() / np.median(r))))
    return dense_w, summary
