#include "sd_log.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "driver/sdmmc_host.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sdmmc_cmd.h"

#include "turn_record.h"

static const char *TAG = "SDLOG";

#define MOUNT_POINT   "/sdcard"
#define SD_LDO_CHAN   4          /* the card's power supply on the Function-EV-Board */
#define QUEUE_LEN     8
#define PATH_MAX_LEN  96

typedef struct {
    char path[PATH_MAX_LEN];
    void *data;
    size_t len;
    bool append;
} job_t;

static bool s_enabled;
static unsigned s_session;
static QueueHandle_t s_queue;

bool sd_log_enabled(void) { return s_enabled; }
unsigned sd_log_session(void) { return s_enabled ? s_session : 0; }

/* mkdir -p for the folders of a file path (everything after /sdcard up to the last '/'). */
static void make_parent_dirs(const char *path)
{
    char tmp[PATH_MAX_LEN];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + strlen(MOUNT_POINT) + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0777) != 0 && errno != EEXIST) {
                ESP_LOGW(TAG, "mkdir %s failed (errno %d)", tmp, errno);
            }
            *p = '/';
        }
    }
}

static void write_job(const job_t *j)
{
    make_parent_dirs(j->path);
    int64_t t0 = esp_timer_get_time();
    FILE *f = fopen(j->path, j->append ? "ab" : "wb");
    if (!f) {
        ESP_LOGW(TAG, "Cannot open %s (errno %d)", j->path, errno);
        return;
    }
    size_t n = fwrite(j->data, 1, j->len, f);
    fclose(f);
    if (n != j->len) {
        ESP_LOGW(TAG, "Short write to %s: %u of %u bytes (card full?)", j->path, (unsigned)n, (unsigned)j->len);
        return;
    }
    ESP_LOGI(TAG, "Wrote %s (%u bytes, %lld ms)", j->path, (unsigned)j->len,
             (long long)((esp_timer_get_time() - t0) / 1000));
}

static void writer_task(void *arg)
{
    job_t j;
    while (true) {
        if (xQueueReceive(s_queue, &j, portMAX_DELAY) == pdTRUE) {
            write_job(&j);
            free(j.data);
        }
    }
}

void sd_log_write(const char *path, void *data, size_t len, bool append)
{
    if (!s_enabled || !data) {
        free(data);
        return;
    }
    job_t j = { .data = data, .len = len, .append = append };
    snprintf(j.path, sizeof(j.path), "%s", path);
    if (xQueueSend(s_queue, &j, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Write queue full: dropped %s", path);
        free(data);
    }
}

/* One more than the highest sNNNN folder under /sdcard/vision. */
static unsigned next_session_number(void)
{
    int highest = 0;
    DIR *d = opendir(TR_ROOT);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            int n = tr_parse_session_dir(e->d_name);
            if (n > highest) {
                highest = n;
            }
        }
        closedir(d);
    }
    return (unsigned)highest + 1;
}

esp_err_t sd_log_init(void)
{
    sd_pwr_ctrl_handle_t pwr = NULL;
    sd_pwr_ctrl_ldo_config_t ldo = { .ldo_chan_id = SD_LDO_CHAN };
    esp_err_t err = sd_pwr_ctrl_new_on_chip_ldo(&ldo, &pwr);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SD power (LDO %d) failed: %s. History logging is off.", SD_LDO_CHAN, esp_err_to_name(err));
        return err;
    }

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;
    host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
    host.pwr_ctrl_handle = pwr;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 4;
    esp_vfs_fat_mount_config_t mount = {
        .format_if_mount_failed = false,   /* never format a card the user put in */
        .max_files = 4,
        .allocation_unit_size = 16 * 1024,
    };
    sdmmc_card_t *card = NULL;
    err = esp_vfs_fat_sdmmc_mount(MOUNT_POINT, &host, &slot, &mount, &card);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "No usable SD card (%s). Insert a FAT32 card to log the conversation history.",
                 esp_err_to_name(err));
        sd_pwr_ctrl_del_on_chip_ldo(pwr);
        return err;
    }
    ESP_LOGI(TAG, "SD card: %s, %llu MB", card->cid.name,
             ((uint64_t)card->csd.capacity * card->csd.sector_size) / (1024 * 1024));

    mkdir(TR_ROOT, 0777);
    s_session = next_session_number();
    s_queue = xQueueCreate(QUEUE_LEN, sizeof(job_t));
    if (!s_queue || xTaskCreate(writer_task, "sd_writer", 6 * 1024, NULL, 2, NULL) != pdPASS) {
        ESP_LOGW(TAG, "Could not start the SD writer task. History logging is off.");
        return ESP_ERR_NO_MEM;
    }
    s_enabled = true;
    ESP_LOGI(TAG, "History is saved under %s/s%04u/", TR_ROOT, s_session);
    return ESP_OK;
}
