import serial, time, datetime, sqlite3, os

PORT = "COM3"   # port de ta carte
DOSSIER = os.path.dirname(os.path.abspath(__file__))   # dossier de index.py
DB = os.path.join(DOSSIER, "mesures.db")

with serial.Serial(PORT, 9600, timeout=1) as s:
    # ---------- Lecture de la carte ----------
    print("En attente des données (la carte redémarre)...")
    brutes, en_cours, fini = [], False, False
    debut = time.time()
    while time.time() - debut < 60:
        l = s.readline().decode("utf-8", errors="ignore").strip()
        if l == "DEBUT_CSV":
            en_cours = True
        elif l == "FIN_CSV":
            fini = True
            break
        elif en_cours and l:
            brutes.append(l)

    if not fini:
        raise SystemExit("Export incomplet : la mémoire de la carte n'est PAS vidée.")

    # La carte envoie du ';' : on découpe, on complète à 7 colonnes
    # et on remplace les valeurs vides par "null"
    lignes = []
    for l in brutes:
        p = [c.strip() for c in l.split(";")]
        p += [""] * (7 - len(p))
        lignes.append([c if c else "null" for c in p[:7]])

    nb_lues = len(lignes) - 1          # [0] = en-tête
    if nb_lues <= 0:
        raise SystemExit("Aucune mesure dans la carte, rien à faire.")

    # ---------- Fichier CSV (séparateur virgule) ----------
    nom = os.path.join(DOSSIER, datetime.datetime.now().strftime("mesures_%Y-%m-%d_%H%M%S.csv"))
    with open(nom, "w", encoding="utf-8-sig", newline="") as f:
        for p in lignes:
            f.write(",".join(p) + "\n")
    print(f"{nb_lues} mesure(s) écrite(s) dans {nom}")

    # ---------- Base de données ----------
    con = sqlite3.connect(DB)
    con.execute("""
        CREATE TABLE IF NOT EXISTS mesures (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            horodatage TEXT UNIQUE,
            pm1 INTEGER,
            pm25 INTEGER,
            pm10 INTEGER,
            latitude REAL,
            longitude REAL
        )
    """)

    nouvelles = 0
    for p in lignes[1:]:
        date, heure, pm1, pm25, pm10, lat, lon = p
        try:
            horodatage = datetime.datetime.strptime(f"{date} {heure}", "%d/%m/%Y %H:%M:%S").isoformat(" ")
            valeurs = (horodatage, int(pm1), int(pm25), int(pm10),
                       None if lat == "null" else float(lat),
                       None if lon == "null" else float(lon))
        except ValueError:
            print(f"Ligne ignorée (invalide) : {','.join(p)}")
            continue
        cur = con.execute(
            "INSERT OR IGNORE INTO mesures (horodatage, pm1, pm25, pm10, latitude, longitude) VALUES (?,?,?,?,?,?)",
            valeurs,
        )
        nouvelles += cur.rowcount
    con.commit()
    total = con.execute("SELECT COUNT(*) FROM mesures").fetchone()[0]
    con.close()
    print(f"{nouvelles} nouvelle(s) mesure(s) ajoutée(s) à la base ({total} au total).")

    # ---------- Vidage de la carte (seulement si tout a réussi) ----------
    s.write(b"c")
    s.flush()
    fin = time.time() + 5
    vide = False
    while time.time() < fin:
        if "Memoire videe" in s.readline().decode("utf-8", errors="ignore"):
            vide = True
            break
    print("Mémoire de la carte vidée." if vide
          else "Pas de confirmation de la carte : vérifie qu'elle est bien vidée.")