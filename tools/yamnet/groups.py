# Gruppi dei suoni: le 521 classi AudioSet di YAMNet raggruppate in poche voci con nomi
# italiani (ASCII: il font dello schermo non ha gli accenti). Gruppo 0 = ignorato (ambienti,
# rumore di fondo, effetti): non diventa mai un evento.
GROUPS = [
    ("ignora", []),
    ("Voce", [(0, 12), 63, 64, 65, 66]),
    ("Risate", [(13, 18)]),
    ("Pianto", [(19, 22)]),
    ("Canto", [(24, 32), 249, 250]),
    ("Musica", [(132, 194), 87, 199, (203, 248), (251, 276)]),
    ("Fischi", [35, 396, 397]),
    ("Tosse e starnuti", [(42, 45)]),
    ("Respiro", [23, 33, 34, (36, 41)]),
    ("Mangiare e corpo", [(49, 55)]),
    ("Passi", [(46, 48)]),
    ("Applausi", [56, 57, 58, 61, 62]),
    ("Cane", [(69, 75), 117]),
    ("Gatto", [(76, 80)]),
    ("Uccelli", [(106, 116)]),
    ("Animali", [67, 68, (81, 86), (88, 105), (118, 131)]),
    ("Pioggia e vento", [(277, 281), (283, 285)]),
    ("Acqua", [282, (286, 291), (364, 366), 368, (438, 450)]),
    ("Fuoco", [292, 293]),
    ("Traffico", [294, (295, 301), (305, 311), 314, 315, 320, 321, (335, 338), (342, 347)]),
    ("Clacson", [302, 303, 312]),
    ("Sirene", [304, (316, 319), 390, 391, 395]),
    ("Treni", [(322, 328), 486]),
    ("Aerei", [(329, 334)]),
    ("Porte", [348, (351, 357), 480]),
    ("Campane e campanelli", [349, 350, (195, 198), (200, 202), 477, 489]),
    ("Telefono", [(383, 388)]),
    ("Allarmi e bip", [382, 389, (392, 394), 313, 475, 476]),
    ("Cucina", [(358, 363), 484, (435, 437)]),
    ("Elettrodomestici", [367, (369, 371), 376, (405, 407), 409, 482]),
    ("Attrezzi", [(339, 341), (398, 404), 408, (410, 419)]),
    ("Tastiera", [(378, 381), 485]),
    ("Botti", [(420, 430)]),
    ("Colpi", [454, 455, (460, 464)]),
    ("Rumori", [(372, 375), 377, (431, 434), (451, 453), 459, (465, 474), 478, 479, 481, 483, 487, 488, (491, 493)]),
    ("TV e radio", [518, 519]),
]


def class_groups(n=521):
    g = [None] * n
    for gi, (_, items) in enumerate(GROUPS):
        for it in items:
            a, b = it if isinstance(it, tuple) else (it, it)
            for c in range(a, b + 1):
                assert g[c] is None, (c, g[c], gi)
                g[c] = gi
    return [x if x is not None else 0 for x in g]
