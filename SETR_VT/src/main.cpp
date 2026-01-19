#include <Arduino.h>
#include <SSD1306Wire.h>
#include "DHTesp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"


// Configuration matérielle
#define SDA_PIN    5    // OLED SDA
#define SCL_PIN    4    // OLED SCL
#define DHT_PIN    15   // DHT22 data
#define RXD_PIN    16   // Serial1 RX ← ESP-IDF TX (GPIO27)
#define TXD_PIN    17   // Serial1 TX → ESP-IDF RX (GPIO26)

// Taille du buffer
static const int BUF_SIZE = 10;
static const TickType_t WAIT_MS  = 4000; // temps max sans CO₂ (en ms)


enum MsgType { MSG_CO2, MSG_TEMP, MSG_HUM };

struct SensorMsg {
  MsgType type;
  float   value;
};

// Buffer et synchronisation
static SensorMsg        buffer[BUF_SIZE];
static int              prodIndex = 0, consIndex = 0;
static SemaphoreHandle_t semEmpty, semFull, mutexBuf;

// Pour mémoriser la dernière valeur
static float lastCO2, lastTemp, lastHum;

// Capteurs & écran
SSD1306Wire display(0x3c, SDA_PIN, SCL_PIN);
DHTesp      dht;


// Producteur CO2 (UART1)
void vProdCO2(void* pv) {
  for (;;) {
    if (Serial1.available()) {
      String line = Serial1.readStringUntil('\n');
      line.trim();
      if (line.startsWith("<CO2:") && line.endsWith(">")) {
        int co2 = line.substring(5, line.length() - 1).toInt();
        
        xSemaphoreTake(semEmpty, portMAX_DELAY);
        xSemaphoreTake(mutexBuf, portMAX_DELAY);
          buffer[prodIndex] = { MSG_CO2, float(co2) };
          prodIndex = (prodIndex + 1) % BUF_SIZE;
        xSemaphoreGive(mutexBuf);
        xSemaphoreGive(semFull);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(50)); 
  }
}


// Producteur Température/Humidité (DHT22)
void vProdDHT(void* pv) {
  dht.setup(DHT_PIN, DHTesp::DHT22);
  for (;;) {
    float T = dht.getTemperature();
    float H = dht.getHumidity();

    // produit Température
    xSemaphoreTake(semEmpty, portMAX_DELAY);
    xSemaphoreTake(mutexBuf, portMAX_DELAY);
      buffer[prodIndex] = { MSG_TEMP, T };
      prodIndex = (prodIndex + 1) % BUF_SIZE;
    xSemaphoreGive(mutexBuf);
    xSemaphoreGive(semFull);

    // produit Humidité
    xSemaphoreTake(semEmpty, portMAX_DELAY);
    xSemaphoreTake(mutexBuf, portMAX_DELAY);
      buffer[prodIndex] = { MSG_HUM, H };
      prodIndex = (prodIndex + 1) % BUF_SIZE;
    xSemaphoreGive(mutexBuf);
    xSemaphoreGive(semFull);

    vTaskDelay(pdMS_TO_TICKS(5000)); 
  }
}


// Consommateur
void vConsDisplay(void* pv) {

  // init écran
  display.init();
  display.flipScreenVertically();
  display.setFont(ArialMT_Plain_10);

  for (;;) {
    // On attend un message 
    if (xSemaphoreTake(semFull, pdMS_TO_TICKS(WAIT_MS)) == pdTRUE) {

      // Lecture du buffer
      xSemaphoreTake(mutexBuf, portMAX_DELAY);
        SensorMsg msg = buffer[consIndex];
        consIndex = (consIndex+1) % BUF_SIZE;
      xSemaphoreGive(mutexBuf);
      xSemaphoreGive(semEmpty);

      // Maj des valeurs
      switch (msg.type) {
        case MSG_CO2:  lastCO2  = msg.value; break;
        case MSG_TEMP: lastTemp = msg.value; break;
        case MSG_HUM:  lastHum  = msg.value;  break;
      }

      // Affichage **uniquement** sur CO₂ (détection)
      if (msg.type == MSG_CO2) {
        display.clear();
        display.setTextAlignment(TEXT_ALIGN_LEFT);
        display.drawString(0,  0, "Temp: " + String(lastTemp,1) + " C");
        display.drawString(0, 16, "Hum : " + String(lastHum,1)   + " %");
        display.drawString(0, 32, "CO2 : " + String(int(lastCO2)) + " ppm");
        display.display();
      }
    }
    else {
      // écran d'attente
      display.clear();
      display.setTextAlignment(TEXT_ALIGN_CENTER);
      display.drawString(64, 16, "En attente");
      display.drawString(64, 32, "de visite...");
      display.display();
    }
  }
}


void setup() {
  
  Serial.begin(115200);
  Serial1.begin(115200, SERIAL_8N1, RXD_PIN, TXD_PIN);

  // création des sémaphores
  semEmpty = xSemaphoreCreateCounting(BUF_SIZE, BUF_SIZE);
  semFull  = xSemaphoreCreateCounting(BUF_SIZE, 0);
  mutexBuf = xSemaphoreCreateMutex();

  // création des tâches
  xTaskCreatePinnedToCore(vProdCO2,    "ProdCO2",   2048, NULL, 2, NULL, 0);
  xTaskCreatePinnedToCore(vProdDHT,    "ProdDHT",   2048, NULL, 1, NULL, 0);
  xTaskCreatePinnedToCore(vConsDisplay,"ConsOLED",  4096, NULL, 1, NULL, 0);
}

void loop() {
}
