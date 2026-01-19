#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"
#include <time.h>
#include "driver/gpio.h"
#include "esp_timer.h"
#include <rom/ets_sys.h>
#include "driver/uart.h"


// HC-SR04 (ultrason) via GPIO
#define TRIGGER_PIN GPIO_NUM_33 
#define ECHO_PIN GPIO_NUM_32
#define DISTANCE_MAX 50 // cm
#define PERIOD  pdMS_TO_TICKS(1000)
int echo_end;
int echo_start;


// MH-Z19B (CO2) via UART
#define TXD_PIN 17
#define RXD_PIN 16
#define RX_BUF_SIZE 1024
const uint8_t cmd_read[9] = { 0xFF, 0x01, 0x86, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79 };
const uint8_t cmd_set_range_5000[9] = {
    0xFF, 0x01, 0x99,       // header + “set range” code
    0x00, 0x00, 0x00,       // 3 octets réservés
    0x13, 0x88,             // 0x1388 = 5000 décimal
    0xCC                    // checksum
};

// COM UART vers l’OLED : TX→27, RX←26
#define COM_TXD_PIN       GPIO_NUM_27
#define COM_RXD_PIN       GPIO_NUM_26

static SemaphoreHandle_t SemDetection;

void vCO2(void *arg){
    uint8_t* data = malloc(RX_BUF_SIZE + 1);

    for(;;) {

        // 1) On attend la détection Ultrason
        if (xSemaphoreTake(SemDetection, portMAX_DELAY) == pdTRUE) {
            printf("vCO2 : réveillée par sémaphore\n");

            // 2) Envoi de la commande MH-Z19B
            uart_flush(UART_NUM_1);
            int w = uart_write_bytes(UART_NUM_1, (const char *)cmd_read, sizeof(cmd_read));
            printf("vCO2 : commande envoyée (%d octets)\n", w);

            // 3) Petit délai pour que le capteur réponde
            vTaskDelay(pdMS_TO_TICKS(100));

            // 4) Lecture de la réponse
            int len = uart_read_bytes(UART_NUM_1, data, RX_BUF_SIZE, pdMS_TO_TICKS(500));
            if (len == 9 && data[0] == 0xFF && data[1] == 0x86) {
                int co2 = data[2] * 256 + data[3];
                printf("vCO2 : Concentration : %d ppm\n", co2);

                // 5) Envoi vers l'Arduino
                char out_CO2[32];
                int n = snprintf(out_CO2, sizeof(out_CO2), "<CO2:%d>\n", co2);
                uart_write_bytes(UART_NUM_2, out_CO2, n);
            } else {
                printf("vCO2 : Erreur lecture (len=%d) data=", len);
                for (int i = 0; i < len && i < 9; i++) {
                    printf("%02X ", data[i]);
                }
                printf("\n");
            }
        }
    }
}

//Tâche Ultrason
void vUltrason(void *pvParameters)
{
    TickType_t lastWake = xTaskGetTickCount();
    for (;;)
    {
        // Génère l’impulsion Trigger
        gpio_set_level(TRIGGER_PIN, 0);
        ets_delay_us(2);
        gpio_set_level(TRIGGER_PIN, 1);
        ets_delay_us(10);
        gpio_set_level(TRIGGER_PIN, 0);

        // Mesure l’écho
        while (!gpio_get_level(ECHO_PIN)) {}
        uint64_t echo_start = esp_timer_get_time();
        while (gpio_get_level(ECHO_PIN)) {}
        uint64_t echo_end = esp_timer_get_time();

        // Calcule distance
        uint64_t duration = echo_end - echo_start;            // µs
        float distance = (duration * 0.034f) / 2.0f;          // cm

        // Si mouvement dans la distance max, on notifie
        if (distance <= DISTANCE_MAX) {
            printf("Ultrason : %.2f cm – détection mouvement\n", distance);
            char out_Ultra[32];
            //int m = snprintf(out_Ultra, sizeof(out_Ultra), "<CO2: %d ppm>\n", distance);
            //uart_write_bytes(UART_NUM_2, out_Ultra, m);
            xSemaphoreGive(SemDetection);
        }

        vTaskDelayUntil(&lastWake, PERIOD);
    }
}



void app_main() { 

    gpio_reset_pin(TRIGGER_PIN);
    gpio_reset_pin(ECHO_PIN);
    gpio_set_direction(ECHO_PIN, GPIO_MODE_INPUT);
    gpio_set_direction(TRIGGER_PIN, GPIO_MODE_OUTPUT);

    const uart_config_t uart_config_CO2 = {
        .baud_rate = 9600,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_APB,
        };
      
    


    uart_driver_install(UART_NUM_1, RX_BUF_SIZE * 2, 0, 0, NULL, 0);
    uart_param_config(UART_NUM_1, &uart_config_CO2);
    uart_set_pin(UART_NUM_1, TXD_PIN, RXD_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    printf("fin init uart1\n");    
    // Initialisation UART pour MH-Z19B (CO2)

    // On envoie la commande de changement de plage 0–5000 ppm
    uart_write_bytes(UART_NUM_1,(const char*)cmd_set_range_5000,
            sizeof(cmd_set_range_5000));
    vTaskDelay(pdMS_TO_TICKS(100));    
    
    const uart_config_t uart_config = {
    .baud_rate = 115200,
    .data_bits = UART_DATA_8_BITS,
    .parity = UART_PARITY_DISABLE,
    .stop_bits = UART_STOP_BITS_1,
    .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
    .source_clk = UART_SCLK_APB,
    };

    // Initialisation UART pour communication ESP
    uart_driver_install(UART_NUM_2, RX_BUF_SIZE * 2, 0, 0, NULL, 0);
    uart_param_config(UART_NUM_2, &uart_config);
    uart_set_pin(UART_NUM_2, COM_TXD_PIN, COM_RXD_PIN,UART_PIN_NO_CHANGE,UART_PIN_NO_CHANGE);

    printf("fin init uart2\n");

    SemDetection = xSemaphoreCreateBinary();

    xTaskCreate(vCO2, "CO2 Task", 2048, NULL, 5, NULL);
    xTaskCreate(vUltrason, "Ultrason Task", 2048, NULL, 5, NULL);
} 


