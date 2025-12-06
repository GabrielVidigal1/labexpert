#include <stdio.h>
#include <math.h>
#include "pico/stdlib.h"
#include "hardware/irq.h"
#include "hardware/pwm.h"
#include "hardware/adc.h"
#include "hardware/timer.h"

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include <stdlib.h>

#define ADC_PIN 26
#define ADC_CHANNEL 0
#define PWM_PIN 28

#define SAMPLE_RATE_HZ 8000
#define RECORD_SECONDS 4
#define BUFFER_SIZE (SAMPLE_RATE_HZ * RECORD_SECONDS)

#define ADC_BIAS 128
#define THRESHOLD 20

uint8_t audio_buffer[BUFFER_SIZE];

volatile int g_audio_position = 0;
int g_pwm_slice_num;

SemaphoreHandle_t xSemaphoreRecordDone;
SemaphoreHandle_t xSemaphorePlayInit;
SemaphoreHandle_t xSemaphorePlayDone;

bool record_timer_callback(struct repeating_timer *t) {
    if (g_audio_position < BUFFER_SIZE) {
        audio_buffer[g_audio_position] = (uint8_t)(adc_read() >> 4);
        g_audio_position++;
        return true; 
    } else {
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;
        xSemaphoreGiveFromISR(xSemaphoreRecordDone, &xHigherPriorityTaskWoken);
        portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
        return false;
    }
}

void pwm_interrupt_handler() {
    pwm_clear_irq(g_pwm_slice_num);

    if (g_audio_position < BUFFER_SIZE) {
        pwm_set_gpio_level(PWM_PIN, audio_buffer[g_audio_position]);
        g_audio_position++;
    } else {
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;
        xSemaphoreGiveFromISR(xSemaphorePlayDone, &xHigherPriorityTaskWoken);
        portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
    }
}

void mic_task(void *p) {
    printf("Mic Task: Iniciada (ADC GP26).\n");

    adc_init();
    adc_gpio_init(ADC_PIN);
    adc_select_input(ADC_CHANNEL);
    
    struct repeating_timer record_timer;

    while (1) {
        printf("\n>>> AGUARDANDO VOZ... <<<\n");
        
        bool voz_detectada = false;
        while (!voz_detectada) {
            uint8_t sample = (uint8_t)(adc_read() >> 4);
            int amplitude = abs((int)sample - ADC_BIAS);

            if (amplitude > THRESHOLD) {
                voz_detectada = true;
            } else {
                vTaskDelay(pdMS_TO_TICKS(5));
            }
        }
        
        printf("Voz detectada! Gravando...\n");

        g_audio_position = 0;
        add_repeating_timer_us(-(1000000 / SAMPLE_RATE_HZ), record_timer_callback, NULL, &record_timer);

        xSemaphoreTake(xSemaphoreRecordDone, portMAX_DELAY);
        cancel_repeating_timer(&record_timer); 
        printf("Gravacao concluida.\n");

        printf("Aplicando filtro (Media Movel)...\n");
        
        for (int i = 2; i < BUFFER_SIZE - 2; i++) {
            uint16_t soma = 0;
            soma += audio_buffer[i-2];
            soma += audio_buffer[i-1];
            soma += audio_buffer[i];
            soma += audio_buffer[i+1];
            soma += audio_buffer[i+2];
            
            audio_buffer[i] = (uint8_t)(soma / 5);
        }
        printf("Filtro aplicado.\n");

        xSemaphoreGive(xSemaphorePlayInit);

        xSemaphoreTake(xSemaphorePlayDone, portMAX_DELAY);
        
        pwm_set_enabled(g_pwm_slice_num, false);
        printf("Reproducao finalizada.\n");
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void play_task(void *p) {
    printf("Play Task: Configurando PWM (GP%d)...\n", PWM_PIN);

    gpio_set_function(PWM_PIN, GPIO_FUNC_PWM);
    g_pwm_slice_num = pwm_gpio_to_slice_num(PWM_PIN);

    pwm_clear_irq(g_pwm_slice_num);
    pwm_set_irq_enabled(g_pwm_slice_num, true);
    irq_set_exclusive_handler(PWM_IRQ_WRAP, pwm_interrupt_handler);
    irq_set_enabled(PWM_IRQ_WRAP, true);

    pwm_config config = pwm_get_default_config();
    pwm_config_set_wrap(&config, 255);
    pwm_config_set_clkdiv(&config, 61.0f); 
    pwm_init(g_pwm_slice_num, &config, false);

    while (1) {
        xSemaphoreTake(xSemaphorePlayInit, portMAX_DELAY);
        
        g_audio_position = 0;
        pwm_set_enabled(g_pwm_slice_num, true);
    }
}

int main() {
    stdio_init_all();
    sleep_ms(2000); 
    printf("===== Lab Audio DSP (Pinos 26 e 28) =====\n");

    xSemaphoreRecordDone = xSemaphoreCreateBinary();
    xSemaphorePlayInit = xSemaphoreCreateBinary();
    xSemaphorePlayDone = xSemaphoreCreateBinary();

    xTaskCreate(mic_task, "MicTask", 4096, NULL, 1, NULL);
    xTaskCreate(play_task, "PlayTask", 1024, NULL, 1, NULL);

    vTaskStartScheduler();

    while (true); 
}