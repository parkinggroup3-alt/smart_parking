#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <ESP32Servo.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>

// ===== WiFi + MQTT =====
const char* ssid         = "Wokwi-GUEST";
const char* mqttHost     = "vd2a1e71.ala.us-east-1.emqxsl.com";
const int   mqttPort     = 8883;
const char* mqttUser     = "smartparking";
const char* mqttPassword = "1234group";

// ===== Topics =====
const char* T_PLACES = "parking22/places";
const char* T_ENTREE = "parking22/entree";
const char* T_CMD    = "parking22/barriere/cmd";
const char* T_METAL  = "parking22/metal";
const char* T_ALERTE = "parking22/alerte";

// ===== Pins =====
const int TRIG[3] = {12, 14, 26};     // ultrasons des 3 places
const int ECHO[3] = {13, 27, 25};
#define IR_PIN    33                  // capteur IR (bouton en simulation) : LOW = obstacle detecte
#define METAL_PIN 4                   // slide switch : HIGH = metal
#define SERVO_PIN 18
#define LED_GREEN 19
#define LED_RED   23
#define BUZZER    15

// ===== Reglages =====
#define SEUIL 15                      // cm : < 15 = place occupee
#define OUVERTURE_MS 5000             // barriere ouverte 5 s
#define DEMO_AUTO true                // true = voitures simulees automatiquement
#define DEMO_PERIODE_MS 20000         // une arrivee toutes les 20 s
const int TOTAL_PLACES = 3;

WiFiClientSecure secureClient;
PubSubClient mqtt(secureClient);
LiquidCrystal_I2C lcd(0x27, 16, 2);
Servo barriere;

String dernierJson = "";
unsigned long lastPublish = 0, closeAt = 0;
int lastIr = LOW, lastMetal = -1;
bool simMetal = false, simIr = false;

// ===== Mesure de distance (cm) =====
float mesurerDistance(int trig, int echo) {
  digitalWrite(trig, LOW);  delayMicroseconds(2);
  digitalWrite(trig, HIGH); delayMicroseconds(10);
  digitalWrite(trig, LOW);
  long duree = pulseIn(echo, HIGH, 30000);
  return duree == 0 ? 999 : duree * 0.0343 / 2;
}

// ===== Barriere =====
void ouvrirBarriere() {
  if (closeAt == 0) {
    barriere.write(90);
    tone(BUZZER, 1500, 300);
    Serial.println("Barriere: OUVERTE");
  }
  closeAt = millis() + OUVERTURE_MS;
}

void fermerBarriere() {
  barriere.write(0);
  closeAt = 0;
  tone(BUZZER, 800, 400);
  Serial.println("Barriere: FERMEE");
}

// ===== Commandes recues (open / close / refuse) =====
void onMessage(char* topic, byte* payload, unsigned int len) {
  String cmd;
  for (unsigned int i = 0; i < len; i++) cmd += (char)payload[i];
  cmd.trim();
  Serial.println("Commande: " + cmd);

  if (cmd == "open") ouvrirBarriere();
  else if (cmd == "close" && closeAt != 0) fermerBarriere();
  else if (cmd == "refuse") tone(BUZZER, 400, 1500);
}

// ===== Connexions =====
void connectMQTT() {
  while (!mqtt.connected()) {
    Serial.print("Connexion EMQX... ");
    if (mqtt.connect("SmartParking-ESP32", mqttUser, mqttPassword)) {
      Serial.println("OK");
      mqtt.subscribe(T_CMD);
    } else {
      Serial.println("echec, nouvel essai");
      delay(3000);
    }
  }
}

void setup() {
  Serial.begin(115200);

  for (int i = 0; i < 3; i++) { pinMode(TRIG[i], OUTPUT); pinMode(ECHO[i], INPUT); }
  pinMode(IR_PIN, INPUT_PULLUP);      // repos = HIGH, obstacle/bouton = LOW
  pinMode(METAL_PIN, INPUT);
  pinMode(LED_GREEN, OUTPUT);
  pinMode(LED_RED, OUTPUT);
  pinMode(BUZZER, OUTPUT);

  ESP32PWM::allocateTimer(0);
  barriere.setPeriodHertz(50);
  barriere.attach(SERVO_PIN, 500, 2400);
  barriere.write(0);

  Wire.begin(21, 22);
  lcd.init();
  lcd.backlight();
  lcd.print("SMART PARKING");
  lcd.setCursor(0, 1);
  lcd.print("Connexion...");

  WiFi.begin(ssid, "", 6);
  while (WiFi.status() != WL_CONNECTED) delay(500);
  secureClient.setInsecure();
  mqtt.setServer(mqttHost, mqttPort);
  mqtt.setCallback(onMessage);
  connectMQTT();

  lcd.clear();
}

// ===== Simulation automatique =====
// Toutes les 20 s : obstacle + metal (voiture). Une fois sur 3 : obstacle sans metal.
void demoAuto() {
  static unsigned long debut = 15000;   // premiere arrivee apres 15 s
  static int compteur = 0;
  if (!DEMO_AUTO || millis() < debut) return;

  unsigned long t = millis() - debut;
  bool voiture = (compteur % 3 != 2);
  simMetal = voiture && t < 2500;       // metal detecte de 0 a 2,5 s
  simIr    = t >= 1000 && t < 2500;     // obstacle detecte de 1 a 2,5 s

  if (t >= 2500) {                      // fin : on prepare la prochaine arrivee
    compteur++;
    debut = millis() + DEMO_PERIODE_MS;
  }
}

void loop() {
  if (!mqtt.connected()) connectMQTT();
  mqtt.loop();
  demoAuto();
  if (closeAt != 0 && millis() > closeAt) fermerBarriere();

  // --- 3 places de parking ---
  int libres = TOTAL_PLACES;
  String json = "{";
  for (int i = 0; i < 3; i++) {
    bool occupe = mesurerDistance(TRIG[i], ECHO[i]) < SEUIL;
    if (occupe) libres--;
    json += "\"p" + String(i + 1) + "\":\"" + (occupe ? "occupe" : "libre") + "\"";
    if (i < 2) json += ",";
    delay(30);
  }
  json += "}";

  if (json != dernierJson || millis() - lastPublish > 10000) {   // au changement + toutes les 10 s
    mqtt.publish(T_PLACES, json.c_str());
    dernierJson = json;
    lastPublish = millis();
  }

  // --- LCD + LEDs ---
  lcd.setCursor(0, 0);
  lcd.print("Libres: " + String(libres) + "/3     ");   // 16 caracteres
  lcd.setCursor(0, 1);
  lcd.print(libres > 0 ? "Parking DISPON. " : "Parking COMPLET ");
  digitalWrite(LED_GREEN, libres > 0);
  digitalWrite(LED_RED,   libres == 0);

  // --- Capteur metal (publie au changement) ---
  int metal = (digitalRead(METAL_PIN) == HIGH || simMetal) ? HIGH : LOW;
  if (metal != lastMetal) {
    mqtt.publish(T_METAL, metal == HIGH ? "1" : "0");
    lastMetal = metal;
  }

  // --- IR : obstacle a l'entree (front montant) ---
  int ir = (digitalRead(IR_PIN) == LOW || simIr) ? HIGH : LOW;   // LOW = detecte
  if (ir == HIGH && lastIr == LOW && closeAt == 0) {
    if (metal == HIGH) {                                          // obstacle + metal = voiture
      Serial.println("VOITURE a l'entree");
      mqtt.publish(T_ENTREE, "{\"vehicule\":true}");
      mqtt.publish(T_CMD, libres > 0 ? "open" : "refuse");        // decision automatique
    } else {                                                      // obstacle seul = pas une voiture
      Serial.println("Obstacle sans metal: ignore");
      mqtt.publish(T_ALERTE, "{\"msg\":\"Obstacle sans metal : ce n'est pas une voiture (ignore)\"}");
    }
  }
  lastIr = ir;

  delay(100);
}
