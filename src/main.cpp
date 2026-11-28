#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <UniversalTelegramBot.h>
#include <ArduinoJson.h>
#include <TinyGPSPlus.h>

// =========================================================================
// 1. CONFIGURACIÓN DE RED Y TELEGRAM
// =========================================================================
const char* WIFI_SSID = "H";
const char* WIFI_PASS = "12345678";

#define BOT_TOKEN "8884297771:AAGu1-my8IqvMSVRaekGGOCf6mSD6uCGX-A"
#define CHAT_ID   "8813661356"

// =========================================================================
// 2. PINES DE HARDWARE (ARGUS-32)
// =========================================================================
const int PIN_TRIG  = 5;
const int PIN_ECHO  = 18;
const int PIN_MOTOR = 19;

const int RXD2 = 16; // Conectado al TX del GPS
const int TXD2 = 17; // Conectado al RX del GPS

// =========================================================================
// 3. OBJETOS Y VARIABLES COMPARTIDAS ENTRE NÚCLEOS
// =========================================================================
WiFiClientSecure client;
UniversalTelegramBot bot(BOT_TOKEN, client);
TinyGPSPlus gps;

TaskHandle_t TareaRedHandle; // Manejador para el Núcleo 0

volatile long distanciaCm = 999; // Compartida entre ambos núcleos
unsigned long tiempoRevisionBot = 0;
unsigned long tiempoEnvioAuto   = 0;
const unsigned long INTERVALO_AUTO_MS = 600000; // Reporte automático cada 60s

// =========================================================================
// FUNCIONES DE TELEGRAM (CORREN EN NÚCLEO 0)
// =========================================================================
void enviarReporteUbicacion(String encabezado) {
  String mensaje = encabezado + "\n\n";
  long distActual = distanciaCm; // Copia segura de la distancia

  if (gps.location.isValid()) {
    String lat = String(gps.location.lat(), 6);
    String lng = String(gps.location.lng(), 6);
    
    mensaje += "🛰️ *Satélites:* " + String(gps.satellites.value()) + "\n";
    mensaje += "📍 *Coordenadas:* `" + lat + ", " + lng + "`\n";
  //  mensaje += "📏 *Obstáculo frontal:* " + String(distActual) + " cm\n\n";
    mensaje += "🗺️ Ver en Google Maps:\n";
    mensaje += "https://maps.google.com/?q=" + lat + "," + lng;
  } else {
    mensaje += "⚠️ *GPS buscando señal satelital...*\n";
  //  mensaje += "📏 *Obstáculo frontal:* " + String(distActual) + " cm\n";
    mensaje += "*(Salga a un área despejada para fijar coordenadas)*";
  }

  bot.sendMessage(CHAT_ID, mensaje, "Markdown");
}

void procesarMensajesNuevos(int numMensajes) {
  for (int i = 0; i < numMensajes; i++) {
    String chat_id = String(bot.messages[i].chat_id);
    String texto = bot.messages[i].text;
    texto.toLowerCase();

    if (chat_id != CHAT_ID) {
      bot.sendMessage(chat_id, "⛔ Acceso denegado. Dispositivo ARGUS-32 privado.", "");
      continue;
    }

    if (texto == "/start" || texto == "/ayuda") {
      String bienvenida = "🧢 *Sistema ARGUS-32 Activo*\n\n";
      bienvenida += "Comandos disponibles:\n";
      bienvenida += "• /ubicacion o /gps - Coordenadas y mapa al instante.\n";
      bienvenida += "• /estado - Verificar sensores y distancia frontal.";
      bot.sendMessage(CHAT_ID, bienvenida, "Markdown");
    } 
    else if (texto == "/ubicacion" || texto == "/gps") {
      enviarReporteUbicacion("🛰️ *[UBICACIÓN SOLICITADA MANUALMENTE]*");
    } 
    else if (texto == "/estado") {
      String estado = "📊 *Estado del Sistema ARGUS-32:*\n";
     // estado += "• Distancia frontal: *" + String(distanciaCm) + " cm*\n";
      estado += "• Señal GPS: *" + String(gps.location.isValid() ? "FIJADA (" + String(gps.satellites.value()) + " sat)" : "Buscando...") + "*";
      bot.sendMessage(CHAT_ID, estado, "Markdown");
    }
  }
}

// =========================================================================
// TAREA DEDICADA AL NÚCLEO 0: GPS + WI-FI + TELEGRAM
// =========================================================================
void tareaRedYGPS(void * parameter) {
  for (;;) {
    // 1. Alimentar GPS constantemente
    while (Serial2.available() > 0) {
      gps.encode(Serial2.read());
    }

    // 2. Gestión de Telegram (sin afectar la vibración del Núcleo 1)
    if (WiFi.status() == WL_CONNECTED) {
      unsigned long ahora = millis();

      if (ahora - tiempoRevisionBot >= 2000) {
        tiempoRevisionBot = ahora;
        int numMensajes = bot.getUpdates(bot.last_message_received + 1);
        while (numMensajes) {
          procesarMensajesNuevos(numMensajes);
          numMensajes = bot.getUpdates(bot.last_message_received + 1);
        }
      }

      if (ahora - tiempoEnvioAuto >= INTERVALO_AUTO_MS) {
        tiempoEnvioAuto = ahora;
        enviarReporteUbicacion("📍 *[REPORTE AUTOMÁTICO DE RUTA]*");
      }
    }

    vTaskDelay(10 / portTICK_PERIOD_MS); // Cede 10ms al sistema operativo FreeRTOS
  }
}

// =========================================================================
// MEDICIÓN ULTRASÓNICA RÁPIDA (CORRE EN NÚCLEO 1)
// =========================================================================
long medirDistanciaRapida() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);

  // Timeout reducido a 12ms (~200 cm máximo) para respuesta ultrarrápida
  long duracion = pulseIn(PIN_ECHO, HIGH, 12000);
  if (duracion == 0) return 999;
  return duracion * 0.034 / 2;
}

// =========================================================================
// SETUP Y LOOP PRINCIPAL (NÚCLEO 1: 100% DEDICADO A PROXIMIDAD Y MOTOR)
// =========================================================================
void setup() {
  Serial.begin(115200);
  Serial2.begin(9600, SERIAL_8N1, RXD2, TXD2);

  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_MOTOR, OUTPUT);
  digitalWrite(PIN_MOTOR, LOW);

  Serial.print("Conectando a Wi-Fi: ");
  Serial.println(WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  client.setInsecure();

  int intentos = 0;
  while (WiFi.status() != WL_CONNECTED && intentos < 30) {
    delay(500);
    Serial.print(".");
    intentos++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n✅ Wi-Fi Conectado! IP: " + WiFi.localIP().toString());
    bot.sendMessage(CHAT_ID, "✅ *ARGUS-32 Encendido (Modo Dual-Core).* Listo para monitoreo.", "Markdown");
  } else {
    Serial.println("\n⚠️ Sin Wi-Fi. Operando en modo local.");
  }

  // Crear tarea paralela en el Núcleo 0 para Red y GPS
  xTaskCreatePinnedToCore(
    tareaRedYGPS,     // Función de la tarea
    "TareaRedYGPS",   // Nombre
    10000,            // Memoria asignada (10 KB para SSL de Telegram)
    NULL,             // Parámetros
    1,                // Prioridad
    &TareaRedHandle,  // Manejador
    0                 // Ejecutar en Núcleo 0
  );
}

unsigned long tiempoSensor = 0;
unsigned long tiempoMotor  = 0;
bool estadoMotor = LOW;

void loop() {
  unsigned long ahora = millis();

  // 1. Medir obstáculo cada 50 ms (20 veces por segundo, respuesta instantánea)
  if (ahora - tiempoSensor >= 50) {
    tiempoSensor = ahora;
    distanciaCm = medirDistanciaRapida();
  }

// 2. Control háptico inmediato (Sensibilidad calibrada para caminar)
  if (distanciaCm > 50) {
    // Camino despejado: motor apagado
    digitalWrite(PIN_MOTOR, LOW);
    estadoMotor = LOW;
  } else if (distanciaCm <= 25) {
    // Peligro muy cerca: vibración continua
    digitalWrite(PIN_MOTOR, HIGH);
    estadoMotor = HIGH;
  } else {
    // Advertencia (entre 26 cm y 85 cm): pulso proporcional
    unsigned long intervalo = map(distanciaCm, 26, 50, 70, 500);
    if (ahora - tiempoMotor >= intervalo) {
      tiempoMotor = ahora;
      estadoMotor = !estadoMotor;
      digitalWrite(PIN_MOTOR, estadoMotor);
    }
  }
}