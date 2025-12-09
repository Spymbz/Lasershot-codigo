#include <LiquidCrystal_I2C.h>
#include "WiFiS3.h"
#include <ArduinoJson.h>

// =======================
// CONFIGURACIÓN DE RED
// =======================
char ssid[] = "NOMBRE_DE_TU_RED"; //CAMBIAR PARA PODER JUGAR, CAMBIAR A RED DISPONIBLE!!!! *nota: no es necesario que este conectado al mismo wifi que el pc que ejecuta el codigo.
char pass[] = "CONTRASEÑA_DE_TU_RED";  //CAMBIAR PARA PODER JUGAR, CAMBIAR A LA CONTRASEÑA DE LA RED!!!

const char* firebaseHost = "link_de_tu_base_de_datos_firebase"; //CAMBIAR POR EL LINK DE TU BASE DE DATOS EN FIREBASE
const int firebasePort = 443;

WiFiSSLClient client;

// =======================
// HARDWARE
// =======================
const int Trigger = 12;
const int Echo = 11;
const int ldrPin[] = {A0, A1, A2, A3};
const int pinLeds[] = {2, 3, 4, 5};
int buzzPin = 9;

LiquidCrystal_I2C lcd(0x27, 16, 2);

// =======================
// VARIABLES DE JUEGO
// =======================
int contador = 0;
int objetivoActual = 0;
const int umbralLuz = 950;

// Configuración Anti-Cheat
const int distanciaMinima = 10; 
long distanciaActual = 0;

// Tiempos
int tiempoJuegoTotal = 60; 
int tiempoRestante = 0;
unsigned long ultimoMillisJuego = 0;
unsigned long ultimoCheckWeb = 0;
unsigned long ultimoRefreshLCD = 0; 

// Estado
String jugadorID = "Invitado";
bool enPartida = false;
bool datosPendientesEnvio = false;

struct DatosPartida {
  String jugador;
  int puntos;
  int tiempo;
} backupData;

// =======================
// SETUP
// =======================
void setup() {
  Serial.begin(115200);
  
  pinMode(Trigger, OUTPUT); pinMode(Echo, INPUT); digitalWrite(Trigger, LOW);
  pinMode(buzzPin, OUTPUT);
  for(int i=0; i<4; i++) {
    pinMode(ldrPin[i], INPUT);
    pinMode(pinLeds[i], OUTPUT);
    digitalWrite(pinLeds[i], LOW);
  }

  lcd.init(); lcd.backlight();
  conectarWiFi();

  // Resetear estado en Firebase al iniciar (Limpieza)
  client.stop(); client.flush();
  if (client.connect(firebaseHost, firebasePort)) {
    String payload = "{\"estado\":\"esperando\", \"iniciar\":false}"; 
    client.print(String("PATCH /config.json HTTP/1.1\r\n") +
                 "Host: " + firebaseHost + "\r\n" +
                 "Content-Type: application/json\r\n" +
                 "Content-Length: " + payload.length() + "\r\n" +
                 "Connection: close\r\n\r\n" +
                 payload);
    
    unsigned long timeout = millis();
    while (client.connected() && millis() - timeout < 1000) {
      if (client.available()) client.read();
    }
    client.stop();
  }
  
  animacionInicio();
  
  lcd.clear(); 
  lcd.setCursor(0, 0); lcd.print("SISTEMA ONLINE");
  lcd.setCursor(0, 1); lcd.print("Inicia desde Web");
}

// =======================
// LOOP PRINCIPAL
// =======================
void loop() {
  if (datosPendientesEnvio) {
    if (intentarReenvio()) datosPendientesEnvio = false;
  }

  if (!enPartida) {
    if (millis() - ultimoCheckWeb > 500) {
      checkFirebaseFast();
      ultimoCheckWeb = millis();
    }
  } else {
    gameLoop();
  }
}

// =======================
// LÓGICA DE JUEGO 
// =======================
void gameLoop() {
  unsigned long currentMillis = millis();

  // 1. Control de Tiempo
  if (currentMillis - ultimoMillisJuego >= 1000) {
    tiempoRestante--;
    ultimoMillisJuego = currentMillis;
    actualizarLCD(); 
    
    if (tiempoRestante <= 0) {
      finalizarPartida();
      return;
    }
  }

  // 2. ANTI-CHEAT (Ultrasonico)
  distanciaActual = leerUltrasonico();
  
  if (distanciaActual > 0 && distanciaActual < distanciaMinima) {
    lcd.setCursor(0, 1); 
    lcd.print("!!! ALEJATE !!! "); 
    return; // Bloqueo de puntos
  } else {
    if (currentMillis - ultimoRefreshLCD > 200) {
      lcd.setCursor(0, 1);
      lcd.print("Dist: " + String(distanciaActual) + "cm     ");
      ultimoRefreshLCD = currentMillis;
    }
  }

  // 3. Lógica de Disparo
  int lectura = analogRead(ldrPin[objetivoActual]);
  if (lectura > umbralLuz) {
    digitalWrite(pinLeds[objetivoActual], LOW);
    tone(buzzPin, 2000, 100);
    
    contador++;
    cambiarObjetivo();
    actualizarLCD(); 
    delay(50); 
  }
}

long leerUltrasonico() {
  digitalWrite(Trigger, LOW); delayMicroseconds(2);
  digitalWrite(Trigger, HIGH); delayMicroseconds(10);
  digitalWrite(Trigger, LOW);
  long duration = pulseIn(Echo, HIGH, 15000); 
  if (duration == 0) return distanciaActual; 
  return duration * 0.034 / 2;
}

void cambiarObjetivo() {
  int nuevo;
  do { nuevo = random(0, 4); } while (nuevo == objetivoActual);
  objetivoActual = nuevo;
  digitalWrite(pinLeds[objetivoActual], HIGH);
}

// =======================
// RED Y FIREBASE
// =======================
void checkFirebaseFast() {
  if (!client.connected()) {
    client.stop(); 
    if (!client.connect(firebaseHost, firebasePort)) return;
  }

  client.print(String("GET /config.json HTTP/1.1\r\n") +
               "Host: " + firebaseHost + "\r\n" +
               "Connection: keep-alive\r\n\r\n");

  unsigned long timeout = millis();
  while (client.available() == 0) {
    if (millis() - timeout > 1500) { client.stop(); return; }
  }

  bool headersPassed = false;
  String jsonBuffer = "";
  while(client.available()) {
    String line = client.readStringUntil('\n');
    if (line == "\r") { headersPassed = true; continue; }
    if (headersPassed) { jsonBuffer += line; }
  }

  StaticJsonDocument<256> doc;
  DeserializationError error = deserializeJson(doc, jsonBuffer);

  if (!error) {
    bool iniciar = doc["iniciar"];
    if (iniciar) {
      Serial.println("🚀 GO!");
      jugadorID = doc["jugador"].as<String>();
      tiempoJuegoTotal = doc["tiempo"].as<int>();
      tiempoRestante = tiempoJuegoTotal;
      contador = 0;
      
      client.stop(); client.flush(); delay(100);

      enviarEstado("jugando");
      prepararHardwareInicio();
      enPartida = true;
      ultimoMillisJuego = millis();
      cambiarObjetivo();
    }
  }
}

void enviarResultados(String jugador, int puntos, int duracion) {
  StaticJsonDocument<256> doc;
  doc["jugador"] = jugador;
  doc["puntuacion_total"] = puntos;
  doc["tiempo_sesion"] = duracion;
  
  JsonObject fechaObj = doc.createNestedObject("fecha");
  fechaObj[".sv"] = "timestamp"; 
  // ------------------------------------------
  
  String jsonOutput;
  serializeJson(doc, jsonOutput);

  client.stop();
  if (client.connect(firebaseHost, firebasePort)) {
    client.print(String("POST /partidas.json HTTP/1.1\r\n") +
                 "Host: " + firebaseHost + "\r\n" +
                 "Content-Type: application/json\r\n" +
                 "Content-Length: " + jsonOutput.length() + "\r\n" +
                 "Connection: close\r\n\r\n" +
                 jsonOutput);
                 
    unsigned long timeout = millis();
    while (client.available() == 0) {
      if (millis() - timeout > 3000) {
        guardarParaReintento(jugador, puntos, duracion);
        return;
      }
    }
  } else {
    guardarParaReintento(jugador, puntos, duracion);
  }
}

void guardarParaReintento(String j, int p, int t) {
  backupData.jugador = j;
  backupData.puntos = p;
  backupData.tiempo = t;
  datosPendientesEnvio = true;
}

bool intentarReenvio() {
  if (WiFi.status() != WL_CONNECTED) conectarWiFi();
  client.stop();
  if (client.connect(firebaseHost, firebasePort)) {
    StaticJsonDocument<256> doc;
    doc["jugador"] = backupData.jugador;
    doc["puntuacion_total"] = backupData.puntos;
    doc["tiempo_sesion"] = backupData.tiempo;
    
    // También aplicamos fecha automática al reintento
    JsonObject fechaObj = doc.createNestedObject("fecha");
    fechaObj[".sv"] = "timestamp";
    
    doc["reintento"] = true;
    String json;
    serializeJson(doc, json);
    
    client.print(String("POST /partidas.json HTTP/1.1\r\n") +
                 "Host: " + firebaseHost + "\r\n" +
                 "Content-Type: application/json\r\n" +
                 "Content-Length: " + json.length() + "\r\n" +
                 "Connection: close\r\n\r\n" +
                 json);
    return true;
  }
  return false;
}

void enviarEstado(String estado) {
  client.stop(); client.flush();
  if (client.connect(firebaseHost, firebasePort)) {
    String payload = "{\"estado\":\"" + estado + "\", \"iniciar\":false}";
    client.print(String("PATCH /config.json HTTP/1.1\r\n") +
                 "Host: " + firebaseHost + "\r\n" +
                 "Content-Type: application/json\r\n" +
                 "Content-Length: " + payload.length() + "\r\n" +
                 "Connection: close\r\n\r\n" +
                 payload);
    
    unsigned long timeout = millis();
    while (client.connected() && millis() - timeout < 1000) {
      if (client.available()) client.read();
    }
    client.stop();
  }
}

// =======================
// UTILIDADES UX
// =======================
void finalizarPartida() {
  enPartida = false;
  
  for(int i=0; i<4; i++) digitalWrite(pinLeds[i], LOW);
  tone(buzzPin, 1000, 500); 
  
  lcd.clear(); 
  lcd.setCursor(0,0); lcd.print("FIN DEL JUEGO!");
  lcd.setCursor(0,1); lcd.print("Puntos: " + String(contador));
  delay(2000); 

  lcd.clear(); lcd.print("Guardando...");
  enviarResultados(jugadorID, contador, tiempoJuegoTotal);
  enviarEstado("finalizado"); 
  
  lcd.clear(); 
  lcd.setCursor(0,0); lcd.print("DATOS GUARDADOS");
  lcd.setCursor(0,1); lcd.print("Mira la Pantalla"); 
  delay(3000);
  
  enviarEstado("esperando");
  lcd.clear(); 
  lcd.setCursor(0, 0); lcd.print("SISTEMA ONLINE");
  lcd.setCursor(0, 1); lcd.print("Inicia desde Web");
}

void prepararHardwareInicio() {
  lcd.clear();
  lcd.print("Jugador:");
  lcd.setCursor(0,1); lcd.print(jugadorID.substring(0,16));
  
  for(int i=0; i<4; i++) { digitalWrite(pinLeds[i], HIGH); delay(100); digitalWrite(pinLeds[i], LOW); }
  for(int i=3; i>=0; i--) { digitalWrite(pinLeds[i], HIGH); delay(100); digitalWrite(pinLeds[i], LOW); }
  for(int i=0; i<3; i++) { tone(buzzPin, 1000, 100); delay(200); }
  tone(buzzPin, 2000, 500);
  
  lcd.clear();
}

void actualizarLCD() {
  lcd.setCursor(0, 0); lcd.print("Pts: " + String(contador) + "   ");
  lcd.setCursor(9, 0); lcd.print("T: " + String(tiempoRestante) + " ");
}

void conectarWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;
  
  lcd.clear(); lcd.print("Conectando...");
  WiFi.disconnect();
  
  while (WiFi.begin(ssid, pass) != WL_CONNECTED) {
    delay(500); Serial.print(".");
  }
  Serial.println("\nWiFi OK");
  lcd.clear(); lcd.print("Conectado!");
  delay(1000);
}

void animacionInicio() {
  for(int i=0; i<4; i++) digitalWrite(pinLeds[i], HIGH);
  delay(500);
  for(int i=0; i<4; i++) digitalWrite(pinLeds[i], LOW);
}