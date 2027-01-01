// Pen drive USB: entrega ao computador o disco montado na RAM (ver disco.c)
#include <string.h>
#include "esp_private/usb_phy.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "tusb.h"
#include "device/dcd.h"
#include "pendrive.h"
#include "atualiza.h"

static volatile int ejetado;

uint8_t const *tud_descriptor_device_cb(void) {
    static const tusb_desc_device_t d = {.bLength = sizeof d, .bDescriptorType = TUSB_DESC_DEVICE,
        .bcdUSB = 0x0200, .bDeviceClass = TUSB_CLASS_MISC, .bDeviceSubClass = MISC_SUBCLASS_COMMON,
        .bDeviceProtocol = MISC_PROTOCOL_IAD, .bMaxPacketSize0 = 64, .idVendor = 0x303A, .idProduct = 0x4003, .bcdDevice = 0x0100,
        .iManufacturer = 1, .iProduct = 2, .iSerialNumber = 3, .bNumConfigurations = 1};
    return (uint8_t const *)&d;
}
uint8_t const *tud_descriptor_configuration_cb(uint8_t index) {
    static const uint8_t c[] = {
        TUD_CONFIG_DESCRIPTOR(1, 3, 0, TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_MSC_DESC_LEN, 0, 100),
        TUD_CDC_DESCRIPTOR(0, 0, 0x82, 8, 0x03, 0x83, 64), // interfaces 0 e 1: serial
        TUD_MSC_DESCRIPTOR(2, 0, 0x01, 0x81, 64)};         // interface 2: pen drive
    return c;
}
uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    static const char *t[] = {"", "LandMeter", "GPS ZL190", "NB88"};
    static uint16_t r[32];
    int n = 1;
    if (!index) r[1] = 0x0409;
    else {
        if (index > 3) return NULL;
        n = strlen(t[index]);
        for (int i = 0; i < n; i++) r[1 + i] = t[index][i];
    }
    r[0] = (TUSB_DESC_STRING << 8) | (2 * n + 2);
    return r;
}
void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor[8], uint8_t product[16], uint8_t rev[4]) {
    memcpy(vendor, "LandMetr", 8); memcpy(product, "GPS ZL190       ", 16); memcpy(rev, "1.0 ", 4);
}
bool tud_msc_test_unit_ready_cb(uint8_t lun) { return !ejetado; }
void tud_msc_capacity_cb(uint8_t lun, uint32_t *blocos, uint16_t *tam) { *blocos = SETORES; *tam = SETOR; }
bool tud_msc_start_stop_cb(uint8_t lun, uint8_t pc, bool start, bool eject) { if (eject && !start) ejetado = 1; return true; }
static int cabe(uint32_t lba, uint32_t off, uint32_t n) { return (uint64_t)lba * SETOR + off + n <= (uint64_t)SETORES * SETOR; }
int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t off, void *buf, uint32_t n) {
    if (!cabe(lba, off, n)) return -1;
    uint8_t s[SETOR];
    for (uint32_t feito = 0, pos = off; feito < n;) {
        uint32_t dentro = pos % SETOR, q = SETOR - dentro < n - feito ? SETOR - dentro : n - feito;
        disco_ler_setor(lba + pos / SETOR, s);
        memcpy((uint8_t *)buf + feito, s + dentro, q);
        feito += q; pos += q;
    }
    return n;
}
bool tud_msc_is_writable_cb(uint8_t lun) { return true; }
int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t off, uint8_t *buf, uint32_t n) {
    if (!cabe(lba, off, n)) return -1;
    uint8_t s[SETOR];
    for (uint32_t feito = 0, pos = off; feito < n;) {
        uint32_t dentro = pos % SETOR, q = SETOR - dentro < n - feito ? SETOR - dentro : n - feito;
        if (q < SETOR) disco_ler_setor(lba + pos / SETOR, s);
        memcpy(s + dentro, buf + feito, q);
        disco_gravar_setor(lba + pos / SETOR, s);
        feito += q; pos += q;
    }
    return n;
}
int32_t tud_msc_scsi_cb(uint8_t lun, uint8_t const cmd[16], void *buf, uint16_t n) {
    tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0);
    return -1;
}

int pendrive(int (*sair)(int)) {
    ejetado = 0;
    static int iniciado; // a pilha USB e ligada uma vez; depois so conecta e desconecta
    if (!iniciado) {
        usb_phy_config_t cfg = {.controller = USB_PHY_CTRL_OTG, .otg_mode = USB_OTG_MODE_DEVICE, .target = USB_PHY_TARGET_INT};
        usb_phy_handle_t phy;
        if (usb_new_phy(&cfg, &phy) || !tusb_init()) return 0;
        iniciado = 1;
    } else tud_connect();
    TickType_t ult = 0;
    for (;;) {
        tud_task_ext(10, false);
        if (cabo_tratar()) { // versao nova gravada: termina de responder e reinicia
            for (int i = 0; i < 100; i++) { tud_task_ext(10, false); vTaskDelay(1); }
            esp_restart();
        }
        if (xTaskGetTickCount() - ult > pdMS_TO_TICKS(30)) {
            ult = xTaskGetTickCount();
            if (sair(tud_mounted()) || (ejetado && atualiza_progresso() < 0)) {
                // sai do barramento sem reiniciar o aparelho e esquece a conexao
                cabo_cancelar();
                tud_disconnect();
                dcd_event_bus_signal(0, DCD_EVENT_UNPLUGGED, false);
                for (int i = 0; i < 20; i++) { tud_task_ext(5, false); vTaskDelay(1); }
                return 1;
            }
            vTaskDelay(1);
        }
    }
}
