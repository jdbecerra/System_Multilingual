#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/i2c_master.h"
#include "driver/i2s_std.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

/* ----- WebSocket ----- */
#include "esp_websocket_client.h"

/* #define WEBSOCKET_URI "ws://192.168.15.153:8000/ws/audio" */
#define WEBSOCKET_URI "ws://100.112.208.53:8000/ws/audio"

static esp_websocket_client_handle_t ws_client = NULL;
static bool ws_connected = false;

/* ----- Para hots ----- */
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "freertos/event_groups.h"

/* #define WIFI_SSID "acacias1-A"
#define WIFI_PASSWORD "FIBRA22-ABR" */

#define WIFI_SSID "Prueba2"
#define WIFI_PASSWORD "tm123456"

#define WIFI_CONNECTED_BIT BIT0

static EventGroupHandle_t wifi_event_group;

static const char *WIFI_TAG = "WIFI";

/* --------------------------- PINES ------------------------*/

#define I2C_SDA GPIO_NUM_8
#define I2C_SCL GPIO_NUM_9

#define I2S_BCLK GPIO_NUM_4
#define I2S_WS GPIO_NUM_5
#define I2S_DIN GPIO_NUM_6

#define WM8960_ADDR 0x1A

/* ------------------------- AUDIO ---------------------------*/

#define SAMPLE_RATE 16000
#define BUFFER_FRAMES 512

/*
 * Segmento máximo almacenado en RAM.
 *
 * 5 s × 16000 muestras/s × 2 bytes
 * = 160000 bytes
 */
#define MAX_SEGMENT_SECONDS 5
#define MAX_SEGMENT_SAMPLES \
    (SAMPLE_RATE * MAX_SEGMENT_SECONDS)

/* ---------------------------- VAD ---------------------------*/

/* #define VAD_START_THRESHOLD 80
#define VAD_STOP_THRESHOLD 40 */
#define VAD_START_THRESHOLD 160
#define VAD_STOP_THRESHOLD 80

#define START_CONFIRM_FRAMES 3
#define STOP_CONFIRM_FRAMES 15

static const char *TAG = "WM8960";

/* ------------------------ HANDLES --------------------------*/

static i2c_master_bus_handle_t i2c_bus;
static i2c_master_dev_handle_t wm8960_dev;

static i2s_chan_handle_t rx_handle;

/* ------------------------- BUFFERS ----------------------------*/

/*
 * I2S recibe:
 *
 * L R L R L R...
 */
static int16_t audio_buffer[BUFFER_FRAMES * 2];

/*
 * Segmento MONO que posteriormente
 * enviaremos al servidor.
 */
static int16_t *segment_buffer = NULL;

static size_t segment_samples = 0;

/* ----------------------- PRE-ROLL ---------------------------*/

/*
 * Guardamos los últimos 3 bloques.
 *
 * Esto evita perder el comienzo de
 * una palabra mientras confirmamos
 * que realmente empezó la voz.
 */

#define PRE_ROLL_SAMPLES \
    (START_CONFIRM_FRAMES * BUFFER_FRAMES)

static int16_t pre_roll[PRE_ROLL_SAMPLES];

static size_t pre_roll_position = 0;

static bool pre_roll_full = false;

/* --------------------- ESTADO VAD ------------------------*/

static bool voice_active = false;

static int start_counter = 0;
static int stop_counter = 0;

/*
 * Primer instante de silencio candidato a fin de voz.
 * Se usa para incluir en la latencia los ~480 ms necesarios
 * para confirmar el final con STOP_CONFIRM_FRAMES.
 */
static int64_t speech_end_candidate_us = 0;

/* ----------------------- MÉTRICAS ------------------------ */

/*
 * Para que la comparación sea justa:
 *
 * contamos únicamente el canal mono.
 *
 * No contamos los dos canales
 * físicos del bus I2S.
 */

static uint64_t total_audio_bytes = 0;

static uint64_t total_voice_bytes = 0;

static uint32_t segment_number = 0;

/* ----------------------- WM8960 WRITE ---------------------------*/

static esp_err_t wm8960_write(
    uint8_t reg,
    uint16_t value)
{
    uint8_t data[2];

    data[0] =
        (reg << 1) |
        ((value >> 8) & 0x01);

    data[1] =
        value & 0xFF;

    return i2c_master_transmit(
        wm8960_dev,
        data,
        sizeof(data),
        1000);
}

/* -------------------------- Wi-Fi ----------------------------*/

static void wifi_event_handler(
    void *arg,
    esp_event_base_t event_base,
    int32_t event_id,
    void *event_data)
{
    if (
        event_base == WIFI_EVENT &&
        event_id == WIFI_EVENT_STA_START)
    {
        ESP_LOGI(
            WIFI_TAG,
            "Conectando a SSID: %s",
            WIFI_SSID);

        esp_wifi_connect();
    }

    else if (
        event_base == WIFI_EVENT &&
        event_id == WIFI_EVENT_STA_DISCONNECTED)
    {
        wifi_event_sta_disconnected_t *event =
            (wifi_event_sta_disconnected_t *)event_data;

        ESP_LOGW(
            WIFI_TAG,
            "-------------------------------");

        ESP_LOGW(
            WIFI_TAG,
            "CONEXION FALLIDA");

        ESP_LOGW(
            WIFI_TAG,
            "Motivo: %d",
            event->reason);

        ESP_LOGW(
            WIFI_TAG,
            "RSSI ultimo: %d dBm",
            event->rssi);

        ESP_LOGW(
            WIFI_TAG,
            "Reintentando en 1 s...");

        ESP_LOGW(
            WIFI_TAG,
            "-------------------------------");

        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_wifi_connect();
    }

    else if (
        event_base == IP_EVENT &&
        event_id == IP_EVENT_STA_GOT_IP)
    {
        ip_event_got_ip_t *event =
            (ip_event_got_ip_t *)event_data;

        ESP_LOGI(
            WIFI_TAG,
            "-------------------------------");

        ESP_LOGI(
            WIFI_TAG,
            "ESP32-S3 CONECTADO");

        ESP_LOGI(
            WIFI_TAG,
            "SSID: %s",
            WIFI_SSID);

        ESP_LOGI(
            WIFI_TAG,
            "IP: " IPSTR,
            IP2STR(&event->ip_info.ip));

        ESP_LOGI(
            WIFI_TAG,
            "Gateway: " IPSTR,
            IP2STR(&event->ip_info.gw));

        ESP_LOGI(
            WIFI_TAG,
            "-------------------------------");

        xEventGroupSetBits(
            wifi_event_group,
            WIFI_CONNECTED_BIT);
    }
}

static void wifi_init(void)
{
    ESP_LOGI(
        WIFI_TAG,
        "Inicializando Wi-Fi...");

    /* ------------------------------- NVS -------------------------------*/

    esp_err_t ret =
        nvs_flash_init();

    if (
        ret == ESP_ERR_NVS_NO_FREE_PAGES ||
        ret == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        ESP_ERROR_CHECK(
            nvs_flash_erase());

        ESP_ERROR_CHECK(
            nvs_flash_init());
    }

    /* ------------------------------- TCP/IP -------------------------------*/

    ESP_ERROR_CHECK(
        esp_netif_init());

    ESP_ERROR_CHECK(
        esp_event_loop_create_default());

    esp_netif_t *sta_netif =
        esp_netif_create_default_wifi_sta();

    if (sta_netif == NULL)
    {
        ESP_LOGE(
            WIFI_TAG,
            "No se pudo crear la interfaz Wi-Fi STA");
        return;
    }

    /* ------------------------------- DRIVER WI-FI -------------------------------*/

    wifi_init_config_t cfg =
        WIFI_INIT_CONFIG_DEFAULT();

    ESP_ERROR_CHECK(
        esp_wifi_init(&cfg));

    /* ------------------------------- EVENTOS -------------------------------*/

    wifi_event_group =
        xEventGroupCreate();

    if (wifi_event_group == NULL)
    {
        ESP_LOGE(
            WIFI_TAG,
            "No se pudo crear el EventGroup Wi-Fi");
        return;
    }

    ESP_ERROR_CHECK(
        esp_event_handler_register(
            WIFI_EVENT,
            ESP_EVENT_ANY_ID,
            &wifi_event_handler,
            NULL));

    ESP_ERROR_CHECK(
        esp_event_handler_register(
            IP_EVENT,
            IP_EVENT_STA_GOT_IP,
            &wifi_event_handler,
            NULL));

    /* ------------------------------- CONFIGURACION STA -------------------------------*/

    wifi_config_t wifi_config = {
        .sta = {
            .ssid = WIFI_SSID,
            .password = WIFI_PASSWORD,

            /*
             * Escaneo de todos los canales 2.4 GHz.
             * No fijamos threshold.authmode durante
             * el diagnostico para evitar rechazos por
             * una diferencia de seguridad WPA2/WPA3.
             */
            .scan_method = WIFI_ALL_CHANNEL_SCAN,
            .sort_method = WIFI_CONNECT_AP_BY_SIGNAL,

            .pmf_cfg = {
                .capable = true,
                .required = false,
            },
        },
    };

    /*
     * Guardar la configuracion solo en RAM durante
     * las pruebas evita que una configuracion Wi-Fi
     * anterior interfiera con el diagnostico.
     */
    ESP_ERROR_CHECK(
        esp_wifi_set_storage(
            WIFI_STORAGE_RAM));

    ESP_ERROR_CHECK(
        esp_wifi_set_mode(
            WIFI_MODE_STA));

    ESP_ERROR_CHECK(
        esp_wifi_set_config(
            WIFI_IF_STA,
            &wifi_config));

    ESP_ERROR_CHECK(
        esp_wifi_start());

    /*
     * Sin ahorro de energia: conveniente para audio
     * y para reducir latencia mas adelante.
     */
    ESP_ERROR_CHECK(
        esp_wifi_set_ps(
            WIFI_PS_NONE));

    ESP_LOGI(
        WIFI_TAG,
        "Esperando conexion...");

    xEventGroupWaitBits(
        wifi_event_group,
        WIFI_CONNECTED_BIT,
        pdFALSE,
        pdTRUE,
        portMAX_DELAY);

    ESP_LOGI(
        WIFI_TAG,
        "Wi-Fi listo");
}

/* ------------------------------- Manejador WebSocket -------------------------------*/

static void websocket_event_handler(
    void *handler_args,
    esp_event_base_t base,
    int32_t event_id,
    void *event_data)
{
    switch (event_id)
    {
    case WEBSOCKET_EVENT_CONNECTED:

        ESP_LOGI(
            "WS",
            "-------------------------------");

        ESP_LOGI(
            "WS",
            "WEBSOCKET CONECTADO AL SERVIDOR");

        ESP_LOGI(
            "WS",
            "-------------------------------");

        ws_connected = true;

        break;

    case WEBSOCKET_EVENT_DISCONNECTED:

        ESP_LOGW(
            "WS",
            "WebSocket desconectado");

        ws_connected = false;

        break;

    case WEBSOCKET_EVENT_DATA:
    {
        esp_websocket_event_data_t *data =
            (esp_websocket_event_data_t *)event_data;

        if (data->data_len > 0)
        {
            ESP_LOGI(
                "WS",
                "Servidor responde: %.*s",
                data->data_len,
                (char *)data->data_ptr);
        }

        break;
    }

    case WEBSOCKET_EVENT_ERROR:

        ESP_LOGE(
            "WS",
            "Error WebSocket");

        break;

    default:
        break;
    }
}

static void websocket_init(void)
{
    ESP_LOGI(
        "WS",
        "Conectando a:");

    ESP_LOGI(
        "WS",
        "%s",
        WEBSOCKET_URI);

    esp_websocket_client_config_t websocket_cfg = {

        .uri = WEBSOCKET_URI,

        /*
         * El componente intentará reconectarse
         * automáticamente.
         */
        .disable_auto_reconnect = false,

        /*
         * Timeout de red.
         */
        .network_timeout_ms = 10000,

        /*
         * Buffer interno.
         *
         * No tiene que medir 160 kB.
         * El componente fragmenta internamente
         * el envío de mensajes grandes.
         */
        .buffer_size = 4096,
    };

    ws_client =
        esp_websocket_client_init(
            &websocket_cfg);

    if (ws_client == NULL)
    {
        ESP_LOGE(
            "WS",
            "No se pudo crear cliente WebSocket");

        return;
    }

    ESP_ERROR_CHECK(
        esp_websocket_register_events(
            ws_client,
            WEBSOCKET_EVENT_ANY,
            websocket_event_handler,
            NULL));

    ESP_ERROR_CHECK(
        esp_websocket_client_start(
            ws_client));
}

/* ------------------------------- I2C -------------------------------*/

static void i2c_init(void)
{
    ESP_LOGI(
        TAG,
        "Inicializando I2C...");

    i2c_master_bus_config_t bus_config = {

        .clk_source =
            I2C_CLK_SRC_DEFAULT,

        .i2c_port =
            I2C_NUM_0,

        .sda_io_num =
            I2C_SDA,

        .scl_io_num =
            I2C_SCL,

        .glitch_ignore_cnt =
            7,

        .flags.enable_internal_pullup =
            true};

    ESP_ERROR_CHECK(
        i2c_new_master_bus(
            &bus_config,
            &i2c_bus));

    ESP_ERROR_CHECK(
        i2c_master_probe(
            i2c_bus,
            WM8960_ADDR,
            1000));

    ESP_LOGI(
        TAG,
        "WM8960 encontrado en 0x1A");

    i2c_device_config_t dev_config = {

        .dev_addr_length =
            I2C_ADDR_BIT_LEN_7,

        .device_address =
            WM8960_ADDR,

        .scl_speed_hz =
            100000};

    ESP_ERROR_CHECK(
        i2c_master_bus_add_device(
            i2c_bus,
            &dev_config,
            &wm8960_dev));
}

/* ------------------------------- WM8960 -------------------------------*/

static void wm8960_init(void)
{
    ESP_LOGI(
        TAG,
        "Configurando WM8960...");

    /* RESET */

    ESP_ERROR_CHECK(
        wm8960_write(
            0x0F,
            0x000));

    vTaskDelay(
        pdMS_TO_TICKS(100));

    /* VMID + VREF */

    ESP_ERROR_CHECK(
        wm8960_write(
            0x19,
            0x0C0));

    vTaskDelay(
        pdMS_TO_TICKS(200));

    /* PLL 24 MHz */

    ESP_ERROR_CHECK(
        wm8960_write(
            0x34,
            0x038));

    ESP_ERROR_CHECK(
        wm8960_write(
            0x35,
            0x031));

    ESP_ERROR_CHECK(
        wm8960_write(
            0x36,
            0x026));

    ESP_ERROR_CHECK(
        wm8960_write(
            0x37,
            0x0E8));

    /* PLL ON */

    ESP_ERROR_CHECK(
        wm8960_write(
            0x1A,
            0x001));

    vTaskDelay(
        pdMS_TO_TICKS(200));

    /* 16 kHz */

    ESP_ERROR_CHECK(
        wm8960_write(
            0x04,
            0x0C5));

    /* I2S 16 bits */

    ESP_ERROR_CHECK(
        wm8960_write(
            0x07,
            0x002));

    /*
     * PGA izquierdo ~18 dB
     */

    ESP_ERROR_CHECK(
        wm8960_write(
            0x00,
            0x12F));

    /*
     * LINPUT1
     * ↓
     * PGA
     * ↓
     * Boost mixer 0 dB
     */

    ESP_ERROR_CHECK(
        wm8960_write(
            0x20,
            0x108));

    /* ADC */

    ESP_ERROR_CHECK(
        wm8960_write(
            0x15,
            0x1C3));

    /* PGA izquierdo */

    ESP_ERROR_CHECK(
        wm8960_write(
            0x2F,
            0x020));

    /* ADC izquierdo */

    ESP_ERROR_CHECK(
        wm8960_write(
            0x19,
            0x0E8));

    vTaskDelay(
        pdMS_TO_TICKS(200));

    ESP_LOGI(
        TAG,
        "WM8960 configurado");
}

/* ------------------------------- I2S -------------------------------*/

static void i2s_init(void)
{
    ESP_LOGI(
        TAG,
        "Inicializando I2S...");

    i2s_chan_config_t chan_cfg =
        I2S_CHANNEL_DEFAULT_CONFIG(
            I2S_NUM_AUTO,
            I2S_ROLE_MASTER);

    ESP_ERROR_CHECK(
        i2s_new_channel(
            &chan_cfg,
            NULL,
            &rx_handle));

    i2s_std_config_t std_cfg = {

        .clk_cfg =
            I2S_STD_CLK_DEFAULT_CONFIG(
                SAMPLE_RATE),

        .slot_cfg =
            I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
                I2S_DATA_BIT_WIDTH_16BIT,
                I2S_SLOT_MODE_STEREO),

        .gpio_cfg = {

            .mclk =
                I2S_GPIO_UNUSED,

            .bclk =
                I2S_BCLK,

            .ws =
                I2S_WS,

            .dout =
                I2S_GPIO_UNUSED,

            .din =
                I2S_DIN,

            .invert_flags = {

                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false}}};

    ESP_ERROR_CHECK(
        i2s_channel_init_std_mode(
            rx_handle,
            &std_cfg));

    ESP_ERROR_CHECK(
        i2s_channel_enable(
            rx_handle));

    ESP_LOGI(
        TAG,
        "I2S iniciado a %d Hz",
        SAMPLE_RATE);
}

/* ------------------------------- PRE-ROLL -------------------------------*/

static void save_to_pre_roll(
    int16_t *buffer,
    int total_values)
{
    /*
     * Solo copiamos canal izquierdo.
     */

    for (
        int i = 0;
        i + 1 < total_values;
        i += 2)
    {
        pre_roll[pre_roll_position] = buffer[i];

        pre_roll_position++;

        if (
            pre_roll_position >=
            PRE_ROLL_SAMPLES)
        {
            pre_roll_position = 0;

            pre_roll_full = true;
        }
    }
}

/* ------------------------------- COPIAR PRE-ROLL AL SEGMENTO -------------------------------*/

static void copy_pre_roll_to_segment(void)
{
    if (!segment_buffer)
    {
        return;
    }

    size_t samples_available =
        pre_roll_full
            ? PRE_ROLL_SAMPLES
            : pre_roll_position;

    if (
        samples_available >
        MAX_SEGMENT_SAMPLES)
    {
        samples_available =
            MAX_SEGMENT_SAMPLES;
    }

    if (pre_roll_full)
    {
        /*
         * Buffer circular:
         *
         * comenzar desde la posición
         * más antigua.
         */

        for (
            size_t i = 0;
            i < samples_available;
            i++)
        {
            size_t index =
                (pre_roll_position + i) %
                PRE_ROLL_SAMPLES;

            segment_buffer[segment_samples++] =
                pre_roll[index];
        }
    }

    else
    {
        memcpy(
            segment_buffer,
            pre_roll,
            samples_available *
                sizeof(int16_t));

        segment_samples =
            samples_available;
    }
}

/* ------------------------------- AGREGAR AUDIO AL SEGMENTO -------------------------------*/

static void append_audio_to_segment(
    int16_t *buffer,
    int total_values)
{
    for (
        int i = 0;
        i + 1 < total_values;
        i += 2)
    {
        if (
            segment_samples >=
            MAX_SEGMENT_SAMPLES)
        {
            return;
        }

        /*
         * Canal izquierdo
         */

        segment_buffer[segment_samples++] =
            buffer[i];
    }
}

/* ------------------------------- FINALIZAR SEGMENTO -------------------------------*/

static void finalize_segment(
    int64_t speech_end_us,
    bool forced_split)
{
    if (
        segment_samples == 0)
    {
        return;
    }

    segment_number++;

    uint64_t segment_bytes =
        segment_samples *
        sizeof(int16_t);

    total_voice_bytes +=
        segment_bytes;

    float duration_seconds =
        segment_samples /
        (float)SAMPLE_RATE;

    float reduction = 0.0f;

    if (
        total_audio_bytes > 0)
    {
        reduction =
            (1.0f -
             ((float)total_voice_bytes /
              (float)total_audio_bytes)) *
            100.0f;
    }

    /* ------------------------------- TIEMPO ESP32 PARA LATENCIA E2E -------------------------------*/

    float esp_pre_server_ms = 0.0f;

    if (
        !forced_split &&
        speech_end_us > 0)
    {
        int64_t now_us =
            esp_timer_get_time();

        esp_pre_server_ms =
            (now_us - speech_end_us) /
            1000.0f;
    }

    ESP_LOGI(
        TAG,
        "");

    ESP_LOGI(
        TAG,
        "-------------------------------");

    ESP_LOGI(
        TAG,
        "SEGMENTO %lu LISTO",
        (unsigned long)segment_number);

    ESP_LOGI(
        TAG,
        "Duracion: %.2f s",
        duration_seconds);

    ESP_LOGI(
        TAG,
        "Muestras: %lu",
        (unsigned long)segment_samples);

    ESP_LOGI(
        TAG,
        "Bytes segmento: %llu",
        (unsigned long long)segment_bytes);

    ESP_LOGI(
        TAG,
        "Bytes totales capturados: %llu",
        (unsigned long long)total_audio_bytes);

    ESP_LOGI(
        TAG,
        "Bytes conservados por VAD: %llu",
        (unsigned long long)total_voice_bytes);

    ESP_LOGI(
        TAG,
        "Reduccion de datos: %.2f %%",
        reduction);

    if (!forced_split)
    {
        ESP_LOGI(
            TAG,
            "Tiempo ESP32 previo al servidor: %.2f ms",
            esp_pre_server_ms);
    }
    else
    {
        ESP_LOGW(
            TAG,
            "Segmento dividido por limite de %d s: no se usa para latencia E2E",
            MAX_SEGMENT_SECONDS);
    }

    ESP_LOGI(
        TAG,
        "-------------------------------");

    /* ------------------------------- ENVIAR METADATOS + AUDIO AL SERVIDOR ------------------------------- */

    if (
        ws_client != NULL &&
        ws_connected &&
        esp_websocket_client_is_connected(ws_client))
    {
        /* -------------------------------------------------
           1. METADATOS JSON
           ------------------------------------------------- */

        char metadata[512];

        int metadata_len =
            snprintf(
                metadata,
                sizeof(metadata),
                "{"
                "\"type\":\"segment_meta\","
                "\"segment_id\":%lu,"
                "\"duration_s\":%.3f,"
                "\"segment_bytes\":%llu,"
                "\"total_audio_bytes\":%llu,"
                "\"total_voice_bytes\":%llu,"
                "\"vad_reduction_pct\":%.2f,"
                "\"esp_pre_server_ms\":%.2f,"
                "\"forced_split\":%s"
                "}",
                (unsigned long)segment_number,
                duration_seconds,
                (unsigned long long)segment_bytes,
                (unsigned long long)total_audio_bytes,
                (unsigned long long)total_voice_bytes,
                reduction,
                esp_pre_server_ms,
                forced_split ? "true" : "false");

        if (
            metadata_len <= 0 ||
            metadata_len >= (int)sizeof(metadata))
        {
            ESP_LOGE(
                "WS",
                "Error construyendo metadatos");

            segment_samples = 0;
            return;
        }

        ESP_LOGI(
            "WS",
            "Enviando metadatos segmento %lu",
            (unsigned long)segment_number);

        int metadata_sent =
            esp_websocket_client_send_text(
                ws_client,
                metadata,
                metadata_len,
                pdMS_TO_TICKS(10000));

        if (metadata_sent < 0)
        {
            ESP_LOGE(
                "WS",
                "Error enviando metadatos");

            segment_samples = 0;
            return;
        }

        /* -------------------------------------------------
           2. AUDIO PCM16 BINARIO
           ------------------------------------------------- */

        int bytes_to_send =
            segment_samples *
            sizeof(int16_t);

        ESP_LOGI(
            "WS",
            "Enviando segmento %lu: %d bytes",
            (unsigned long)segment_number,
            bytes_to_send);

        int sent =
            esp_websocket_client_send_bin(
                ws_client,
                (const char *)segment_buffer,
                bytes_to_send,
                pdMS_TO_TICKS(10000));

        if (sent >= 0)
        {
            ESP_LOGI(
                "WS",
                "Segmento enviado: %d bytes",
                sent);
        }
        else
        {
            ESP_LOGE(
                "WS",
                "Error enviando segmento");
        }
    }
    else
    {
        ESP_LOGW(
            "WS",
            "WebSocket no conectado. Segmento no enviado.");
    }

    segment_samples = 0;
}

/* ------------------------------- PROCESAR AUDIO + VAD -------------------------------*/

static void process_audio(
    int16_t *buffer,
    int total_values)
{
    int frames = 0;

    int64_t sum = 0;

    /* ------------------------------- Contar datos capturados -------------------------------*/

    /*
     * total_values incluye L y R.
     *
     * Nosotros usamos solo L:
     *
     * total_values / 2 muestras mono.
     */

    int mono_samples =
        total_values / 2;

    total_audio_bytes +=
        mono_samples *
        sizeof(int16_t);

    /* ------------------------------- Pre-roll ------------------------------- */

    save_to_pre_roll(
        buffer,
        total_values);

    /* ------------------------------- CALCULAR DC ------------------------------- */

    for (
        int i = 0;
        i + 1 < total_values;
        i += 2)
    {
        sum += buffer[i];

        frames++;
    }

    if (
        frames == 0)
    {
        return;
    }

    int32_t mean =
        sum / frames;

    /* ------------------------------- CALCULAR AC -------------------------------*/

    int64_t ac_sum = 0;

    for (
        int i = 0;
        i + 1 < total_values;
        i += 2)
    {
        int32_t value =
            (int32_t)buffer[i] -
            mean;

        if (
            value < 0)
        {
            value = -value;
        }

        ac_sum += value;
    }

    int32_t ac_average =
        ac_sum / frames;

    /* ------------------------------- SILENCIO ------------------------------- */

    if (
        !voice_active)
    {
        if (
            ac_average >=
            VAD_START_THRESHOLD)
        {
            start_counter++;

            if (
                start_counter >=
                START_CONFIRM_FRAMES)
            {
                voice_active = true;

                start_counter = 0;

                stop_counter = 0;

                speech_end_candidate_us = 0;

                segment_samples = 0;

                /*
                 * Recuperar aproximadamente
                 * los 96 ms anteriores.
                 */

                copy_pre_roll_to_segment();

                ESP_LOGI(
                    TAG,
                    "");

                ESP_LOGI(
                    TAG,
                    ">>> INICIO DE VOZ <<<");

                ESP_LOGI(
                    TAG,
                    "AC = %ld",
                    (long)ac_average);
            }
        }

        else
        {
            start_counter = 0;
        }
    }

    /* ------------------------------- VOZ -------------------------------*/

    else
    {
        /*
         * Guardar audio actual.
         */

        append_audio_to_segment(
            buffer,
            total_values);

        /*
         * Buffer lleno.
         */

        if (
            segment_samples >=
            MAX_SEGMENT_SAMPLES)
        {
            ESP_LOGW(
                TAG,
                "Segmento alcanzo limite de %d s",
                MAX_SEGMENT_SECONDS);

            finalize_segment(
                esp_timer_get_time(),
                true);

            /*
             * Seguimos en VOZ.
             *
             * Si la persona continúa
             * hablando comenzamos otro
             * fragmento.
             */
        }

        /* ------------------------------- DETECTAR FIN -------------------------------*/

        if (
            ac_average <=
            VAD_STOP_THRESHOLD)
        {
            /*
             * Primer bloque que parece silencio.
             * Guardamos este instante como fin aproximado
             * de la fala. Si vuelve la voz antes de confirmar,
             * descartamos este candidato.
             */
            if (stop_counter == 0)
            {
                speech_end_candidate_us =
                    esp_timer_get_time();
            }

            stop_counter++;

            if (
                stop_counter >=
                STOP_CONFIRM_FRAMES)
            {
                voice_active = false;

                stop_counter = 0;

                start_counter = 0;

                ESP_LOGI(
                    TAG,
                    "<<< FIN DE VOZ >>>");

                finalize_segment(
                    speech_end_candidate_us,
                    false);

                speech_end_candidate_us = 0;
            }
        }

        else
        {
            stop_counter = 0;
            speech_end_candidate_us = 0;
        }
    }

    /* ------------------------------- ESTADO -------------------------------*/

    static int status_counter = 0;

    status_counter++;

    /*
     * Mostrar estado cada 4 buffers
     * para no saturar el monitor.
     */

    if (
        status_counter >= 4)
    {
        status_counter = 0;

        ESP_LOGI(
            TAG,
            "AC:%ld | Estado:%s | Buffer:%lu muestras",
            (long)ac_average,

            voice_active
                ? "VOZ"
                : "SILENCIO",

            (unsigned long)
                segment_samples);
    }
}

/* ------------------------------- MAIN -------------------------------*/

void app_main(void)
{
    ESP_LOGI(
        TAG,
        "-------------------------------");

    ESP_LOGI(
        TAG,
        "WM8960 + ESP32-S3");

    ESP_LOGI(
        TAG,
        "VAD + BUFFER + METRICAS");

    ESP_LOGI(
        TAG,
        "-------------------------------");

    /* ------------------------------- Reservar buffer -------------------------------*/

    segment_buffer =
        heap_caps_malloc(
            MAX_SEGMENT_SAMPLES *
                sizeof(int16_t),

            MALLOC_CAP_8BIT);

    if (
        segment_buffer == NULL)
    {
        ESP_LOGE(
            TAG,
            "No se pudo reservar memoria para segmento");

        return;
    }

    ESP_LOGI(
        TAG,
        "Buffer reservado: %d bytes",
        MAX_SEGMENT_SAMPLES *
            sizeof(int16_t));

    /* ------------------------------- Inicialización -------------------------------*/

    i2c_init();

    wm8960_init();

    i2s_init();

    wifi_init(); /* Wi-Fi */

    websocket_init(); /* WebSocket */

    ESP_LOGI(
        TAG,
        "Sistema listo");

    ESP_LOGI(
        TAG,
        "Audio: PCM16 Mono / %d Hz",
        SAMPLE_RATE);

    ESP_LOGI(
        TAG,
        "Segmento maximo: %d segundos",
        MAX_SEGMENT_SECONDS);

    /* ------------------------------- LOOP ------------------------------- */

    while (1)
    {
        size_t bytes_read = 0;

        esp_err_t result =
            i2s_channel_read(
                rx_handle,
                audio_buffer,
                sizeof(audio_buffer),
                &bytes_read,
                portMAX_DELAY);

        if (
            result == ESP_OK &&
            bytes_read > 0)
        {
            int total_values =
                bytes_read /
                sizeof(int16_t);

            process_audio(
                audio_buffer,
                total_values);
        }

        else
        {
            ESP_LOGE(
                TAG,
                "Error leyendo I2S: %s",
                esp_err_to_name(result));
        }
    }
}