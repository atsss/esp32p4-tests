#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char *TAG = "FREERTOS_TEST";

// Task A: Execute every 1 second
void task_a(void *pvParameters)
{
    int counter = 0;

    while (1)
    {
        counter++;

        ESP_LOGI(TAG, "Task A running. Counter: %d", counter);

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

// Task B: Execute every 2 seconds
void task_b(void *pvParameters)
{
    int counter = 0;

    while (1)
    {
        counter++;

        ESP_LOGI(TAG, "Task B running. Counter: %d", counter);

        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "Starting FreeRTOS test");

    // Create Task A
    xTaskCreate(
        task_a,
        "Task_A",
        2048,
        NULL,
        5,
        NULL
    );

    // Create Task B
    xTaskCreate(
        task_b,
        "Task_B",
        2048,
        NULL,
        5,
        NULL
    );

    ESP_LOGI(TAG, "Both tasks have been created");
}
