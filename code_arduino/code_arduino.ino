#include <SoftwareSerial.h>
#include <TinyGPSPlus.h>
#include <Wire.h>
#include <EEPROM.h>
#include <Seeed_HM330X.h>
#include <PCF85063TP.h>   // fichier : avec un F

const int buttonPin = 3;
const bool FORCER_REGLAGE = false;   // true pour re-régler le RTC sur l'heure du PC

SoftwareSerial gpsSerial(4, 5);
TinyGPSPlus gps;

HM330X sensor;
uint8_t buf[30];

PCD85063TP clock;         // classe : avec un D

// ---------- LED RGB ----------
const int LED_R = 9, LED_G = 10, LED_B = 11;   // les 3 pattes doivent être PWM (9, 10, 11 le sont sur Uno)
const bool ANODE_COMMUNE = false;              // true si la patte commune de ta LED va au 5V
const unsigned long DUREE_AFFICHAGE = 10000;   // ms d'affichage du résultat (0 = reste allumée)

// Seuils en ug/m3 : vert <= orange < rouge (à ajuster)
const uint16_t SEUIL_PM25_ORANGE = 15, SEUIL_PM25_ROUGE = 35;
const uint16_t SEUIL_PM10_ORANGE = 45, SEUIL_PM10_ROUGE = 100;

unsigned long ledExtinction = 0;

// ---------- Buzzer ---------- // NOUVEAU BUZZER
const int BUZZER = 7;                                   // buzzer PASSIF : + sur la broche 7, - sur GND
const uint16_t MELODIE[] = {523, 659, 784, 659};        // do, mi, sol, mi (Hz) : une note par clignotement
const uint16_t NB_NOTES = sizeof(MELODIE) / sizeof(MELODIE[0]);
const uint16_t FREQ_VERT = 262;                         // grave
const uint16_t FREQ_ORANGE = 800;                       // medium
const uint16_t FREQ_ROUGE = 2000;                       // aigu

void led(uint8_t r, uint8_t g, uint8_t b) {
  if (ANODE_COMMUNE) { r = 255 - r; g = 255 - g; b = 255 - b; }
  analogWrite(LED_R, r);
  analogWrite(LED_G, g);
  analogWrite(LED_B, b);
}

void lireGPS() {
  while (gpsSerial.available() > 0) gps.encode(gpsSerial.read());
}

// NOUVEAU BUZZER : joue une fréquence pendant 'duree' ms (freq = 0 : silence), tout en lisant le GPS
void son(uint16_t freq, unsigned long duree) {
  unsigned long debut = millis();
  unsigned long dernier = micros();
  unsigned long demi = freq ? 500000UL / freq : 0;   // demi-période en µs
  bool etat = false;
  while (millis() - debut < duree) {
    if (freq && micros() - dernier >= demi) {
      dernier = micros();
      etat = !etat;
      digitalWrite(BUZZER, etat);
    }
    lireGPS();
  }
  digitalWrite(BUZZER, LOW);
}

// Clignote en blanc (250 ms allumée / 250 ms éteinte) avec une note à chaque allumage
void clignoterBlanc(unsigned long duree) {
  unsigned long debut = millis();
  unsigned long dernier = micros();
  bool etatBuz = false;
  long phasePrec = -1;
  while (millis() - debut < duree) {
    long phase = (millis() - debut) / 250;
    bool allume = (phase % 2 == 0);

    if (phase != phasePrec) {                       // on ne touche à la LED qu'au changement de phase
      phasePrec = phase;
      if (allume) led(255, 255, 255);
      else { led(0, 0, 0); digitalWrite(BUZZER, LOW); etatBuz = false; }
    }

    if (allume) {                                   // NOUVEAU BUZZER : note de la mélodie
      unsigned long demi = 500000UL / MELODIE[(phase / 2) % NB_NOTES];
      if (micros() - dernier >= demi) {
        dernier = micros();
        etatBuz = !etatBuz;
        digitalWrite(BUZZER, etatBuz);
      }
    }
    lireGPS();
  }
  led(0, 0, 0);
  digitalWrite(BUZZER, LOW);
}

void afficherNiveau(uint16_t pm25, uint16_t pm10) {
  if (pm25 > SEUIL_PM25_ROUGE || pm10 > SEUIL_PM10_ROUGE) {
    led(255, 0, 0);                                 // rouge
    son(FREQ_ROUGE, 150); son(0, 100);              // NOUVEAU BUZZER : deux bips aigus
    son(FREQ_ROUGE, 150);
  } else if (pm25 > SEUIL_PM25_ORANGE || pm10 > SEUIL_PM10_ORANGE) {
    led(255, 60, 0);                                // orange
    son(FREQ_ORANGE, 400);                          // NOUVEAU BUZZER : un son medium
  } else {
    led(0, 255, 0);                                 // vert
    son(FREQ_VERT, 600);                            // NOUVEAU BUZZER : un son grave
  }
  if (DUREE_AFFICHAGE > 0) ledExtinction = millis() + DUREE_AFFICHAGE;
}

// ---------- Stockage EEPROM ----------
// Adresse 0-1 : nombre de mesures (uint16_t). Mesures à partir de l'adresse 2.
struct Mesure {
  uint8_t annee, mois, jour, heure, minute, seconde;  // année = 2000 + annee
  uint16_t pm1, pm25, pm10;
  int32_t lat, lon;                                   // degrés x 1 000 000 (0 = pas de fix)
};

const int ADRESSE_DEBUT = 2;
uint16_t nbMesures = 0;

uint16_t capaciteMax() {
  return (EEPROM.length() - ADRESSE_DEBUT) / sizeof(Mesure);
}

void sauverNb() { EEPROM.put(0, nbMesures); }

void print2(int v) {
  if (v < 10) Serial.print('0');
  Serial.print(v);
}

void printCoord(int32_t v) {
  if (v < 0) { Serial.print('-'); v = -v; }
  Serial.print(v / 1000000L);
  Serial.print('.');
  long f = v % 1000000L;
  for (long p = 100000L; p > 1 && f < p; p /= 10) Serial.print('0');
  Serial.print(f);
}

// ---------- Réglage RTC depuis l'heure de compilation ----------
void reglerDepuisCompilation() {
  const char *mois = "JanFebMarAprMayJunJulAugSepOctNovDec";
  char m[4] = {__DATE__[0], __DATE__[1], __DATE__[2], 0};
  int mo = (strstr(mois, m) - mois) / 3 + 1;
  int d  = atoi(__DATE__ + 4);
  int y  = atoi(__DATE__ + 7);
  int h  = atoi(__TIME__);
  int mi = atoi(__TIME__ + 3);
  int s  = atoi(__TIME__ + 6);

  int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  int yy = y - (mo < 3);
  int dow = (yy + yy / 4 - yy / 100 + yy / 400 + t[mo - 1] + d) % 7;
  uint8_t jours[7] = {SUN, MON, TUE, WED, THU, FRI, SAT};

  clock.fillByYMD(y, mo, d);
  clock.fillByHMS(h, mi, s);
  clock.fillDayOfWeek(jours[dow]);
  clock.setTime();
  Serial.println(F("RTC regle sur l'heure du PC."));
}

// ---------- Export CSV ----------
void exporterCSV() {
  Serial.println(F("DEBUT_CSV"));
  Serial.println(F("Date;Heure;PM1.0 (ug/m3);PM2.5 (ug/m3);PM10 (ug/m3);Latitude;Longitude"));
  for (uint16_t i = 0; i < nbMesures; i++) {
    Mesure x;
    EEPROM.get(ADRESSE_DEBUT + i * sizeof(Mesure), x);
    print2(x.jour);  Serial.print('/');
    print2(x.mois);  Serial.print('/');
    Serial.print(2000 + x.annee); Serial.print(';');
    print2(x.heure);  Serial.print(':');
    print2(x.minute); Serial.print(':');
    print2(x.seconde); Serial.print(';');
    Serial.print(x.pm1);  Serial.print(';');
    Serial.print(x.pm25); Serial.print(';');
    Serial.print(x.pm10); Serial.print(';');
    if (x.lat != 0 || x.lon != 0) {
      printCoord(x.lat); Serial.print(';');
      printCoord(x.lon);
    } else {
      Serial.print(';');   // pas de fix GPS : colonnes vides
    }
    Serial.println();
  }
  Serial.println(F("FIN_CSV"));
}

// ---------- Enregistrement d'une mesure ----------

-------
// CŒUR DU SYSTÈME : enregistrerMesure()
// -----------------------------------------------------------------------------
// Cette fonction est déclenchée lorsqu'un utilisateur appuie sur le bouton.
//
// Elle réalise l'ensemble du processus de mesure :
//
// 1. Indique qu'une analyse est en cours grâce à la LED RGB et au buzzer.
// 2. Récupère la date et l'heure via le module RTC.
// 3. Lit les concentrations de particules PM1.0, PM2.5 et PM10
//    à l'aide du capteur HM3301.
// 4. Récupère la position GPS.
// 5. Évalue la qualité de l'air selon les seuils définis.
// 6. Informe l'utilisateur du résultat via la LED RGB et le buzzer.
// 7. Stocke la mesure dans l'EEPROM.
//
// Cette fonction représente le cœur du projet PollenBall.
// -----------------------------------------------------------------------------
void enregistrerMesure() {
  Serial.println(F("\n----------------------------------------"));
  Serial.println(F("=== MESURE ==="));

  if (nbMesures >= capaciteMax()) {
    Serial.println(F("MEMOIRE PLEINE : exporte le CSV puis envoie 'c' pour vider."));
    return;
  }

  Mesure x;

  clignoterBlanc(5000);   // 5 s de blanc clignotant + mélodie

  clock.getTime();
  x.annee = clock.year; x.mois = clock.month; x.jour = clock.dayOfMonth;
  x.heure = clock.hour; x.minute = clock.minute; x.seconde = clock.second;

  if (sensor.read_sensor_value(buf, 29) != NO_ERROR) {
    Serial.println(F("Erreur lecture particules : mesure non enregistree."));
    led(255, 0, 255);                       // violet = erreur
    ledExtinction = millis() + 3000;
    return;
  }
  x.pm1  = (uint16_t)buf[4] << 8 | buf[5];
  x.pm25 = (uint16_t)buf[6] << 8 | buf[7];
  x.pm10 = (uint16_t)buf[8] << 8 | buf[9];
  afficherNiveau(x.pm25, x.pm10);           // vert / orange / rouge + son

  if (gps.location.isValid()) {
    x.lat = (int32_t)(gps.location.lat() * 1000000.0);
    x.lon = (int32_t)(gps.location.lng() * 1000000.0);
  } else {
    x.lat = 0; x.lon = 0;  
    // Aucune position GPS valide n'a pu être obtenue.
    // La mesure est tout de même enregistrée afin de ne pas perdre
    // les données de particules.           
  }

  EEPROM.put(ADRESSE_DEBUT + nbMesures * sizeof(Mesure), x);
  nbMesures++;
  sauverNb();                      
  // Mise à jour du nombre total de mesures enregistrées
  // dans l'EEPROM afin de pouvoir les retrouver après redémarrage.

  // Affichage des résultats dans le moniteur série.
  // Ces informations permettent de vérifier la mesure,
  // les concentrations de particules et la position GPS.

  print2(x.jour); Serial.print('/'); print2(x.mois); Serial.print('/'); Serial.print(2000 + x.annee);
  Serial.print(' ');
  print2(x.heure); Serial.print(':'); print2(x.minute); Serial.print(':'); print2(x.seconde);
  Serial.println();
  Serial.print(F("PM1.0 : ")); Serial.println(x.pm1);
  Serial.print(F("PM2.5 : ")); Serial.println(x.pm25);
  Serial.print(F("PM10  : ")); Serial.println(x.pm10);
  if (x.lat != 0 || x.lon != 0) {
    Serial.print(F("Lat   : ")); printCoord(x.lat); Serial.println();
    Serial.print(F("Lon   : ")); printCoord(x.lon); Serial.println();
  } else {
    Serial.println(F("GPS   : pas de fix (position non enregistree)"));
  }
  Serial.print(F("Enregistre : "));
  Serial.print(nbMesures); Serial.print('/'); Serial.println(capaciteMax());
  Serial.println(F("----------------------------------------\n"));
}

void setup() {
  Serial.begin(9600);

  pinMode(buttonPin, INPUT_PULLUP);
  pinMode(LED_R, OUTPUT);
  pinMode(LED_G, OUTPUT);
  pinMode(LED_B, OUTPUT);
  led(0, 0, 0);
  pinMode(BUZZER, OUTPUT);                  // NOUVEAU BUZZER
  digitalWrite(BUZZER, LOW);                // NOUVEAU BUZZER
  gpsSerial.begin(9600);
  Wire.begin();
  clock.begin();

  EEPROM.get(0, nbMesures);
  if (nbMesures > capaciteMax()) nbMesures = 0;   // EEPROM vierge (0xFFFF)

  // Export automatique au branchement du PC
  exporterCSV();

  clock.getTime();
  if (FORCER_REGLAGE || clock.year < 24) reglerDepuisCompilation();

  Serial.println(F("Initialisation du capteur HM3301..."));
  if (sensor.init()) {
    Serial.println(F("ERREUR : HM3301 non detecte sur A4/A5 !"));
  } else {
    Serial.println(F("HM3301 detecte ! Stabilisation du ventilateur (10 secondes)..."));
    delay(10000);
  }

  Serial.println(F("=== SYSTEME PRET === (e = exporter CSV, c = vider la memoire)"));
}

void loop() {
  lireGPS();

  // extinction automatique de la LED après l'affichage du résultat
  if (ledExtinction != 0 && millis() > ledExtinction) {
    led(0, 0, 0);
    ledExtinction = 0;
  }

  if (Serial.available() > 0) {
    char c = Serial.read();
    if (c == 'e') exporterCSV();
    if (c == 'c') {
      nbMesures = 0;
      sauverNb();
      Serial.println(F("Memoire videe."));
    }
  }

  // Détection de l'appui sur le bouton.
  // L'appui déclenche une nouvelle analyse de l'environnement.
  if (digitalRead(buttonPin) == LOW) {
    delay(50);
    if (digitalRead(buttonPin) == LOW) {
      while (digitalRead(buttonPin) == LOW);
      enregistrerMesure();
    }
  }
}