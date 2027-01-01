// Firmware NB-88 v5.17 (experimental). Pinos em ../HARDWARE.md
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/i2c.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "atualiza.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_wifi.h"
#include "esp_ota_ops.h"
#include "esp_heap_caps.h"
#include "driver/temperature_sensor.h"
#include "driver/uart.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_random.h"
#include "esp_system.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/rtc_cntl_reg.h"
#include "fonte.h"
#include "pendrive.h"
#include "dados.h"
#include "esp_partition.h"
#include "esp_image_format.h"

#define VERSAO "5.27"
#define PRETO 0x0000
#define BRANCO 0xFFFF
#define VERDE 0x07E0
#define VERMELHO 0xF800
#define AZUL 0x001F
#define AMARELO 0xFFE0

static spi_device_handle_t tela;
static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t cali;

/* ---------- tela ---------- */
static void spi_env(const void *d, int n, int dados) {
    if (!n) return;
    spi_transaction_t t = {.length = n * 8, .tx_buffer = d};
    gpio_set_level(4, dados);
    ESP_ERROR_CHECK(spi_device_polling_transmit(tela, &t));
}
static void cmd(uint8_t c, const uint8_t *d, int n) {
    static uint8_t b[32];
    b[0] = c; spi_env(b, 1, 0);
    if (n) { memcpy(b, d, n); spi_env(b, n, 1); }
}
static int tema, destaque; // tema: 0 escuro, 1 claro; destaque: cor dos itens
static const uint16_t CORES[2][4] = {{VERDE, 0x07FF, 0xFD20, 0xF81F}, {0x0400, 0x0012, 0xC300, 0x8010}};
static uint16_t pintar(uint16_t c) {
    if (c == VERDE) return CORES[tema][destaque];
    if (!tema) return c;
    return c == PRETO ? BRANCO : c == BRANCO ? PRETO : c == AMARELO ? 0x001F : c;
}
// A barra de cima esta na tela? Limpar a tela inteira tira; barra() poe de volta. Enquanto esta, ler_tecla()
// a renova a cada segundo, em qualquer tela (antes, em varias telas ela so mudava ao entrar ou sair).
static int barra_em_uso;
static int64_t barra_em; // quando a barra foi desenhada pela ultima vez
static void ret(int x, int y, int w, int h, uint16_t cor) {
    if (x == 0 && y == 0 && w == 240 && h == 320) barra_em_uso = 0;
    cor = pintar(cor);
    static uint8_t linha[480];
    if (x < 0 || y < 0 || x + w > 240 || y + h > 320 || w <= 0 || h <= 0) return;
    uint8_t c[4] = {x >> 8, x, (x + w - 1) >> 8, x + w - 1};
    uint8_t r[4] = {y >> 8, y, (y + h - 1) >> 8, y + h - 1};
    cmd(0x2A, c, 4); cmd(0x2B, r, 4); cmd(0x2C, NULL, 0);
    for (int i = 0; i < w; i++) { linha[2 * i] = cor >> 8; linha[2 * i + 1] = cor; }
    while (h--) spi_env(linha, w * 2, 1);
}
// janela de pintura
static void janela(int x, int y, int w, int h) {
    uint8_t c[4] = {x >> 8, x, (x + w - 1) >> 8, x + w - 1};
    uint8_t r[4] = {y >> 8, y, (y + h - 1) >> 8, y + h - 1};
    cmd(0x2A, c, 4); cmd(0x2B, r, 4); cmd(0x2C, NULL, 0);
}
// celula 6x10 (2 linhas para acento); envia o caractere inteiro de uma vez
static void texto(int x, int y, const char *s, int esc, uint16_t cor, uint16_t fundo) {
    static DMA_ATTR uint8_t bloco[24 * 40 * 2];
    // sobre faixa vermelha, amarela ou azul o texto fica como foi pedido
    if (fundo == PRETO) { cor = pintar(cor); fundo = pintar(fundo); }
    for (; *s && x + 6 * esc <= 240 && esc <= 4; s++, x += 6 * esc) {
        int ch = (uint8_t)*s, acento = 0; // 1 agudo, 2 til, 3 circunflexo, 4 cedilha
        if (ch == 0xC3 && s[1]) {
            int u = (uint8_t)*++s & ~0x20;
            ch = u == 0x87 ? 'C' : u <= 0x83 ? 'A' : u <= 0x8A ? 'E' : u <= 0x8D ? 'I' : u <= 0x95 ? 'O' : 'U';
            acento = u == 0x87 ? 4 : (u == 0x83 || u == 0x95) ? 2 : (u == 0x82 || u == 0x8A || u == 0x94) ? 3 : 1;
        }
        if (ch == 0xC2 && (uint8_t)s[1] == 0xB0) { s++; ch = 1; } // grau
        if (ch >= 'a' && ch <= 'z') ch -= 32;
        if (ch != 1 && (ch < 32 || ch > 90)) ch = ' ';
        static const uint8_t marca[4][2] = {{0, 0}, {0x08, 0x04}, {0x0A, 0x14}, {0x04, 0x0A}}; // bit 0 = coluna esquerda
        int n = 0;
        for (int py = 0; py < 10 * esc; py++) {
            int lin = py / esc;
            for (int px = 0; px < 6 * esc; px++) {
                int col = px / esc, on = 0;
                static const uint8_t grau[5] = {0, 6, 9, 6, 0};
                if (lin >= 2 && col < 5) on = (ch == 1 ? grau[col] : FONTE[ch - 32][col]) >> (lin - 2) & 1;
                if (acento >= 1 && acento <= 3 && lin < 2) on = marca[acento][lin] >> col & 1;
                if (acento == 4 && lin == 9) on = col == 2;
                uint16_t c = on ? cor : fundo;
                bloco[n++] = c >> 8; bloco[n++] = c;
            }
        }
        janela(x, y, 6 * esc, 10 * esc);
        spi_env(bloco, n, 1);
    }
}
// a tela mostra branco enquanto reinicia: a luz fica apagada (e travada) ate ter o que mostrar
static void luz_antes_de_reiniciar(void) {
    ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
    gpio_set_direction(15, GPIO_MODE_OUTPUT);
    gpio_set_level(15, 0);
    gpio_hold_en(15);
}
static void tela_init(void) {
    gpio_set_direction(15, GPIO_MODE_OUTPUT);
    gpio_set_level(15, 0);
    gpio_hold_dis(15);
    esp_register_shutdown_handler(luz_antes_de_reiniciar);
    gpio_set_direction(4, GPIO_MODE_OUTPUT);
    gpio_set_direction(8, GPIO_MODE_OUTPUT);
    spi_bus_config_t bus = {.mosi_io_num = 6, .miso_io_num = -1, .sclk_io_num = 5,
                            .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = 4096};
    spi_device_interface_config_t dev = {.clock_speed_hz = 40000000, .mode = 0,
                                         .spics_io_num = 3, .queue_size = 1};
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
    ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &dev, &tela));
    gpio_set_level(8, 0); vTaskDelay(100); gpio_set_level(8, 1); vTaskDelay(120);
    static const uint8_t ini[] = { // cmd, n, dados
        0x36,1,0x00, 0x3A,1,0x55, 0xB2,5,0x0C,0x0C,0,0x33,0x33, 0xB7,1,0x45, 0xBB,1,0x2B,
        0xC0,1,0x2C, 0xC2,2,1,0xFF, 0xC3,1,0x11, 0xC4,1,0x20, 0xC6,1,0x0F, 0xD0,1,0xA4,
        0xE0,14,0xD0,0,5,0x0E,0x15,0x0D,0x37,0x43,0x47,9,0x15,0x12,0x16,0x19,
        0xE1,14,0xD0,0,5,0x0D,0x0C,6,0x2D,0x44,0x40,0x0E,0x1C,0x18,0x16,0x19 };
    for (int i = 0; i < sizeof ini; i += 2 + ini[i + 1]) cmd(ini[i], ini + i + 2, ini[i + 1]);
    cmd(0x11, NULL, 0); vTaskDelay(120); cmd(0x29, NULL, 0);
    ret(0, 0, 240, 320, PRETO);
    ledc_timer_config_t tm = {.speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = 13,
                              .timer_num = LEDC_TIMER_2, .freq_hz = 330};
    ledc_channel_config_t ch = {.gpio_num = 15, .speed_mode = LEDC_LOW_SPEED_MODE,
                                .channel = LEDC_CHANNEL_0, .timer_sel = LEDC_TIMER_2, .duty = 6000};
    ESP_ERROR_CHECK(ledc_timer_config(&tm));
    ESP_ERROR_CHECK(ledc_channel_config(&ch));
}

/* ---------- AW9523B: energia e teclado ---------- */
static uint8_t p1 = 0x10; // P1_4 = segura a energia
static void aw_w(uint8_t reg, uint8_t v) {
    uint8_t b[2] = {reg, v};
    i2c_master_write_to_device(I2C_NUM_0, 0x58, b, 2, 50);
}
static uint8_t aw_r(uint8_t reg) {
    uint8_t v = 0xFF;
    i2c_master_write_read_device(I2C_NUM_0, 0x58, &reg, 1, &v, 1, 50);
    return v;
}
static void expansor_init(void) {
    i2c_config_t c = {.mode = I2C_MODE_MASTER, .sda_io_num = 13, .scl_io_num = 14,
                      .sda_pullup_en = 1, .scl_pullup_en = 1, .master.clk_speed = 400000};
    ESP_ERROR_CHECK(i2c_param_config(I2C_NUM_0, &c));
    ESP_ERROR_CHECK(i2c_driver_install(I2C_NUM_0, c.mode, 0, 0, 0));
    // resetar o expansor solta a linha que segura a energia: so ao ligar do zero, nunca num reinicio
    gpio_set_level(21, 1);
    gpio_set_direction(21, GPIO_MODE_OUTPUT);
    if (esp_reset_reason() == ESP_RST_POWERON) { gpio_set_level(21, 0); vTaskDelay(5); gpio_set_level(21, 1); }
    vTaskDelay(5);
    aw_w(0x12, 0xFF); aw_w(0x13, 0xFF); // todos como GPIO
    aw_w(0x03, p1);                     // energia antes de virar saida
    aw_w(0x04, 0xFF); aw_w(0x05, 0x68); // P0 entrada; P1 saida, menos P1_3, P1_5 e P1_6
}
// bit 13: botao de ligar; bits 0-11: matriz (coluna*4 + linha); bit 12: GPIO0 (so vale depois de ser visto em 1)
static int teclas(void) {
    static int gpio0_ok;
    int m = 0;
    if (gpio_get_level(0)) gpio0_ok = 1;
    else if (gpio0_ok) m = 1 << 12;
    // Uma coluna em baixo de cada vez e as outras em alto. (Na 5.22 e 5.23 as outras ficavam soltas e
    // nenhuma tecla respondia no aparelho: esta leitura e a que funciona nesta placa.)
    for (int c = 0; c < 3; c++) {
        aw_w(0x03, p1 | (7 & ~(1 << c)));
        m |= (~aw_r(0x00) & 0x0F) << (c * 4);
    }
    aw_w(0x03, p1);
    uint8_t reg = 0, v;
    if (!i2c_master_write_read_device(I2C_NUM_0, 0x58, &reg, 1, &v, 1, 50) && (v & 0x20)) m |= 1 << 13;
    return m;
}
/* ---------- som: PWM no GPIO 9, amplificador ligado pelo P1_7 do expansor ---------- */
static int som = 1; // 1 ligado
static void bip(const int *notas, int n, int ms) {
    static int pronto;
    if (!pronto) {
        ledc_timer_config_t tm = {.speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = 10, .timer_num = LEDC_TIMER_3, .freq_hz = 1000};
        ledc_channel_config_t ch = {.gpio_num = 9, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = LEDC_CHANNEL_2, .timer_sel = LEDC_TIMER_3};
        if (ledc_timer_config(&tm) || ledc_channel_config(&ch)) return;
        pronto = 1;
    }
    p1 |= 0x80; aw_w(0x03, p1); vTaskDelay(20);
    for (int i = 0; i < n; i++) {
        ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_3, notas[i]);
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2, 150); // volume moderado
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2);
        vTaskDelay(ms);
    }
    ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2, 0);
    p1 &= ~0x80; aw_w(0x03, p1);
}
static void som_ok(void) { static const int n[] = {1047, 1319, 1568}; if (som) bip(n, 3, 120); }
static int medicao_guardar(void);
static void led46(int pct);
static void led45(int pct);
static int apagada;
static void brilho_aplicar(void);
static void linha_txt(int y, uint16_t cor, const char *fmt, ...);
static void tela_carga(void);
static void tela_despedida(void);
static void desligar(void) {
    if (apagada) { apagada = 0; brilho_aplicar(); } // para a despedida aparecer
    medicao_guardar();
    led46(0); led45(0);
    esp_wifi_stop(); // sem efeito se o Wi-Fi nao estiver ligado
    tela_despedida(); // dura 5 segundos
    while (teclas()) vTaskDelay(50);
    p1 = 0; aw_w(0x03, 0);
    vTaskDelay(1000);
    // ainda vivo = alimentado pelo cabo: apaga a tela e espera uma tecla
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    // a linha de energia fica solta: ao tirar o cabo o aparelho apaga
    tela_carga();
    esp_restart();
}
static void modo_gravacao(void) {
    medicao_guardar();
    ret(0, 0, 240, 320, PRETO);
    texto(3, 90, "MODO GRAVAÇÃO", 3, AMARELO, PRETO);
    linha_txt(150, BRANCO, "A TELA VAI APAGAR.");
    linha_txt(180, BRANCO, "PARA SAIR, APERTE");
    linha_txt(204, BRANCO, "O BOTÃO DE RESET.");
    vTaskDelay(4000);
    REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    esp_restart();
}

/* ---------- GPS ---------- */
typedef struct { double lat, lon, alt, hdop; int fix, sats, d, mes, ano, h, min, frases, vistos, sinal, bytes, v[5], f[5], antena; char ident[24]; int64_t quando;
                 double rumo, vel; int64_t rumo_em; } gps_t; // rumo em graus e velocidade em m/s; rumo_em: quando o rumo foi medido
static gps_t gps = {.hdop = 99.9}; // escrito so pela tarefa do GPS
// sistemas: 0 GPS, 1 BeiDou, 2 GLONASS, 3 Galileo, 4 outros (QZSS)
typedef struct { uint8_t prn, elev, snr; uint16_t az; } sat_t;
#define SPS 20 // satelites guardados por sistema
#define USO 24 // usados por sistema (duas frases GSA)
typedef struct { sat_t s[5][SPS]; uint8_t n[5], uso[5][USO], nuso[5], tem_gsa; float pdop, vdop; } ceu_t;
static ceu_t ceu; // escrito so pela tarefa do GPS, com a trava abaixo
static portMUX_TYPE trava = portMUX_INITIALIZER_UNLOCKED;
static gps_t gps_ler(void) {
    portENTER_CRITICAL(&trava); gps_t g = gps; portEXIT_CRITICAL(&trava);
    if (esp_timer_get_time() - g.quando > 3000000) { g.fix = 0; g.sats = 0; }
    return g;
}
static ceu_t ceu_ler(void) { portENTER_CRITICAL(&trava); ceu_t c = ceu; portEXIT_CRITICAL(&trava); return c; }
static int luz_nivel = 1, luz_qual; // lanterna: forca (0 a 3) e qual luz (0 branca, 1 ultravioleta)
static int fuso = -3, formato = 1; // horas do UTC; 0 graus, 1 graus min, 2 graus min seg
static double graus(const char *v, const char *h) {
    double x = atof(v), g = trunc(x / 100); // em double: lixo na serial nao estoura
    double r = g + (x - g * 100) / 60;
    return (*h == 'S' || *h == 'W') ? -r : r;
}
static void nmea(char *l, gps_t *g) {
    char *ast = strchr(l, '*');
    if (l[0] != '$' || !ast) return;
    uint8_t soma = 0;
    for (char *p = l + 1; p < ast; p++) soma ^= *p;
    if (soma != strtol(ast + 1, NULL, 16)) return;
    *ast = 0;
    g->frases++;
    char *f[20] = {0}; int n = 0;
    for (char *p = l; p && n < 20;) { f[n++] = p; p = strchr(p, ','); if (p) *p++ = 0; }
    if (strlen(f[0]) < 6) return;
    // copia de trabalho do ceu; a cada posicao nova (GGA) as listas recomecam
    static ceu_t w; static int novo_uso, novo_gsv[5];
    if (!strcmp(f[0] + 3, "GGA") && n > 9) {
        novo_uso = 1; for (int i = 0; i < 5; i++) novo_gsv[i] = 1;
        g->fix = atoi(f[6]); g->sats = atoi(f[7]);
        g->hdop = *f[8] ? atof(f[8]) : 99.9;
        if (g->fix) { // posicao impossivel (lixo na serial que passou na soma) nao entra
            double la = graus(f[2], f[3]), lo = graus(f[4], f[5]);
            if (fabs(la) <= 90 && fabs(lo) <= 180) { g->lat = la; g->lon = lo; g->alt = atof(f[9]); }
            else g->fix = 0;
        }
    } else if (!strcmp(f[0] + 3, "GSV") && n > 3) {
        // uma sequencia por constelacao: GP (GPS), BD/GB (BeiDou), GL, GA e outras
        int k = f[0][1] == 'G' && f[0][2] == 'P' ? 0 : f[0][2] == 'B' || f[0][1] == 'B' ? 1 : f[0][2] == 'L' ? 2 : f[0][2] == 'A' ? 3 : 4;
        static int forte[5]; // cada frase traz ate 4 satelites
        if (atoi(f[2]) == 1) {
            // receptor de duas faixas manda uma sequencia por faixa: a segunda so acrescenta
            if (novo_gsv[k]) { novo_gsv[k] = 0; g->v[k] = 0; forte[k] = 0; w.n[k] = 0; }
            if (atoi(f[3]) > g->v[k]) g->v[k] = atoi(f[3]);
        }
        for (int i = 7; i < n; i += 4) if (atoi(f[i]) > forte[k]) forte[k] = atoi(f[i]);
        for (int i = 4; i + 3 < n; i += 4) { // numero, elevacao, azimute, sinal
            int prn = atoi(f[i]), el = atoi(f[i + 1]), az = atoi(f[i + 2]), snr = atoi(f[i + 3]);
            if (prn < 1 || prn > 255) continue;
            snr = snr < 0 ? 0 : snr > 99 ? 99 : snr;
            int j = 0;
            while (j < w.n[k] && w.s[k][j].prn != prn) j++;
            if (j < w.n[k]) { if (snr > w.s[k][j].snr) w.s[k][j].snr = snr; continue; } // ja esta na lista
            if (w.n[k] >= SPS) continue;
            // elevacao 255 = ainda sem posicao no ceu (campo vazio)
            w.s[k][w.n[k]++] = (sat_t){prn, !*f[i + 1] ? 255 : el < 0 ? 0 : el > 90 ? 90 : el, snr, az < 0 || az > 359 ? 0 : az};
        }
        if (atoi(f[2]) == atoi(f[1])) {
            g->f[k] = forte[k];
            g->vistos = 0; g->sinal = 0;
            for (int q = 0; q < 5; q++) { g->vistos += g->v[q]; if (g->f[q] > g->sinal) g->sinal = g->f[q]; }
            portENTER_CRITICAL(&trava); ceu = w; portEXIT_CRITICAL(&trava);
        }
    } else if (!strcmp(f[0] + 3, "GSA") && n > 17) { // satelites usados na posicao: campos 3 a 14
        int sis = n > 18 ? atoi(f[18]) : 0; // NMEA 4.1 diz o sistema no fim
        int k = f[0][1] == 'G' && f[0][2] == 'P' ? 0 : f[0][2] == 'B' || f[0][1] == 'B' ? 1 : f[0][2] == 'L' ? 2 : f[0][2] == 'A' ? 3 : f[0][2] == 'Q' ? 4 : -1;
        if (k < 0) k = sis == 1 ? 0 : sis == 2 ? 2 : sis == 3 ? 3 : sis == 4 ? 1 : sis >= 5 ? 4 : -1;
        if (novo_uso) { novo_uso = 0; memset(w.nuso, 0, sizeof w.nuso); } // primeira frase desta posicao
        for (int i = 3; i <= 14; i++) {
            int prn = atoi(f[i]);
            if (prn < 1 || prn > 255) continue;
            int q = k;
            // sem o sistema informado: procura o numero entre os satelites a vista, depois vai pela faixa
            for (int s = 0; s < 5 && q < 0; s++)
                for (int j = 0; j < w.n[s]; j++) if (w.s[s][j].prn == prn) { q = s; break; }
            if (q < 0) q = prn <= 32 ? 0 : prn >= 65 && prn <= 96 ? 2 : prn >= 193 ? 4 : 1;
            int j = 0;
            while (j < w.nuso[q] && w.uso[q][j] != prn) j++;
            if (j == w.nuso[q] && w.nuso[q] < USO) w.uso[q][w.nuso[q]++] = prn; // sem repetir
        }
        w.pdop = *f[15] ? atof(f[15]) : 0; w.vdop = *f[17] ? atof(f[17]) : 0;
        w.tem_gsa = 1;
        portENTER_CRITICAL(&trava); ceu = w; portEXIT_CRITICAL(&trava);
    } else if (!strcmp(f[0] + 3, "TXT") && n > 4) { // modulos chineses avisam o estado da antena
        if (strchr(f[4], '=') && !g->ident[0]) snprintf(g->ident, sizeof g->ident, "%s", f[4]);
        if (strstr(f[4], "ANTENNA OK")) g->antena = 1;
        else if (strstr(f[4], "ANTENNA OPEN")) g->antena = 2;
        else if (strstr(f[4], "ANTENNA SHORT")) g->antena = 3;
    } else if (!strcmp(f[0] + 3, "RMC") && n > 9 && strlen(f[1]) >= 6 && strlen(f[9]) == 6) {
        // rumo do movimento: so vale andando (parado, o GPS nao sabe para onde o aparelho aponta)
        double nos = *f[7] ? atof(f[7]) : 0, rumo = *f[8] ? atof(f[8]) : -1;
        if (f[2][0] == 'A' && nos >= 0 && nos < 2000) {
            g->vel = nos * 0.514444;
            if (g->vel >= 0.5 && rumo >= 0 && rumo < 360) { g->rumo = rumo; g->rumo_em = esp_timer_get_time(); }
        }
        int t = atoi(f[1]), d = atoi(f[9]);
        if (d / 10000 < 1 || d / 10000 > 31 || d / 100 % 100 < 1 || d / 100 % 100 > 12) return;
        g->h = t / 10000; g->min = t / 100 % 100;
        g->d = d / 10000; g->mes = d / 100 % 100; g->ano = d % 100;
        g->h += fuso; // Tocantins: -3
        if (g->h < 0) {
            g->h += 24;
            static const int dm[] = {31,31,28,31,30,31,30,31,31,30,31,30,31};
            if (--g->d == 0) {
                if (--g->mes == 0) { g->mes = 12; g->ano--; }
                g->d = dm[g->mes] + (g->mes == 2 && g->ano % 4 == 0);
            }
        }
    }
}
static void gps_tarefa(void *x) {
    uart_config_t c = {.baud_rate = 115200, .data_bits = UART_DATA_8_BITS,
                       .stop_bits = UART_STOP_BITS_1, .source_clk = UART_SCLK_DEFAULT};
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_2, 2048, 0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(UART_NUM_2, &c));
    ESP_ERROR_CHECK(uart_set_pin(UART_NUM_2, 17, 18, -1, -1));
    char l[128]; int n = 0; uint8_t b;
    gps_t g = gps;
    for (;;) {
        if (uart_read_bytes(UART_NUM_2, &b, 1, 100) != 1) continue;
        g.bytes++;
        if (b == '\n') {
            l[n] = 0; n = 0;
            int antes = g.frases; nmea(l, &g);
            if (g.frases != antes) g.quando = esp_timer_get_time();
            portENTER_CRITICAL(&trava); gps = g; portEXIT_CRITICAL(&trava);
            static int64_t aviso_serial;
            if (esp_timer_get_time() - aviso_serial > 5000000) { // acompanhar pela serial, sem coordenadas
                aviso_serial = esp_timer_get_time();
                printf("GPS bytes=%d frases=%d vistos=%d usados=%d sinal=%d fix=%d antena=%d\n", g.bytes, g.frases, g.vistos, g.sats, g.sinal, g.fix, g.antena);
            }
        }
        else if (b != '\r' && n < 127) l[n++] = b;
    }
}

/* ---------- telas ---------- */
enum { CIMA, BAIXO, ESQ, DIR, OK, VOLTAR, MARCAR, MENU, MAIS, MENOS, AJUSTE, LIGA, N_TECLAS };
static int mapa[N_TECLAS]; // mascara de cada tecla, aprendida ao ligar

static int brilho = 4; // 0 (luz apagada, tela funcionando) a 5
static int preco; // reais por hectare; 0 = nao mostrar valor
static int passo_m = 3; // na caminhada, grava um ponto a cada tantos metros (1 a 200)
static int bat_modo; // 0 porcentagem, 1 milivolts no pino, 2 escondida
// o que acontece quando o tempo de tela acaba: 0 apaga so a luz, 1 desliga o LCD tambem
static int lcd_modo, lcd_dormindo;
static void lcd_dormir(int dormir) {
    if (dormir == lcd_dormindo) return;
    lcd_dormindo = dormir;
    if (dormir) { cmd(0x28, NULL, 0); cmd(0x10, NULL, 0); vTaskDelay(pdMS_TO_TICKS(10)); }
    else { cmd(0x11, NULL, 0); vTaskDelay(pdMS_TO_TICKS(120)); cmd(0x29, NULL, 0); }
}
static void brilho_aplicar(void) {
    lcd_dormir(0);
    static const int duty[6] = {0, 800, 2000, 3800, 6000, 8100};
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty[brilho]);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}
static void brilho_mudar(int novo) {
    brilho = novo < 0 ? 0 : novo > 5 ? 5 : novo;
    brilho_aplicar();
    nvs_handle_t h;
    if (brilho && !nvs_open("nb88", NVS_READWRITE, &h)) { nvs_set_i32(h, "brilho", brilho); nvs_commit(h); nvs_close(h); }
}

// Devolve um aperto novo (filtrado). Atalhos: liga/desliga por 2 s desliga
// (antes de aprendida, qualquer tecla por 4 s); ESQUERDA + DIREITA por 3 s = modo de gravacao.
// uma tecla aprendida que nao seja o botao de ligar: prova de que o teclado esta sendo lido direito
static int tecla_conhecida(int m) {
    for (int i = 0; i < LIGA; i++) if (mapa[i] && !(mapa[i] & 0x1000) && m == mapa[i]) return 1; // 0x1000: GPIO 0, fora da matriz
    return 0;
}
static int ler_tecla_crua(void);
static int apagada; // tela apagada por tempo
static const int TEMPOS[] = {0, 1, 2, 5, 10, 30}; // minutos; 0 = nunca
static int apaga = 2;
// a primeira tecla lida confirma a versao recebida sem fio; sem isso, ao religar volta a anterior
// protecao termica pela temperatura do chip; indice 0 = desligada
static const int TERMICAS[] = {0, 60, 65, 70, 75, 80};
static int termica = 4;
static int temperatura(void);
static int64_t ligado_em; // quando saiu da tela de carga
static void linha_txt(int y, uint16_t cor, const char *fmt, ...);
static int quente(void) { // 1 depois de 3 leituras seguidas acima do limite, uma a cada 2 s
    static int64_t ult; static int seguidas;
    if (esp_timer_get_time() - ult < 2000000) return seguidas >= 3;
    ult = esp_timer_get_time();
    if (ult - ligado_em < 60000000LL) return 0; // primeiro minuto livre para mudar o ajuste
    seguidas = TERMICAS[termica] && temperatura() >= TERMICAS[termica] ? seguidas + 1 : 0;
    return seguidas >= 3;
}
static int usa_lupa; // a tela atual usa os botoes da lupa para zoom
static int64_t ultima_tecla; // para apagar a tela por tempo
static void barra(void);
static int ler_tecla(void) {
    static int confirmada, engolir;
    static int desligando;
    // nunca no meio de uma atualizacao pelo Wi-Fi
    if (!desligando && atualiza_progresso() < 0 && quente()) {
        desligando = 1;
        brilho_aplicar();
        ret(0, 0, 240, 320, PRETO);
        linha_txt(100, VERMELHO, "MUITO QUENTE!");
        linha_txt(140, BRANCO, "CHIP A %d°C", temperatura());
        linha_txt(180, BRANCO, "DESLIGANDO...");
        vTaskDelay(3000);
        desligar();
    }
    int m = ler_tecla_crua();
    if (tecla_conhecida(m) && !confirmada) { confirmada = 1; esp_ota_mark_app_valid_cancel_rollback(); }
    // tela apagada por tempo sem tecla; a primeira tecla so acende
    int64_t agora = esp_timer_get_time(); int aperta = teclas() != 0;
    if (barra_em_uso && !apagada && agora - barra_em > 1000000) barra(); // hora, sinal e carga em dia
    if (!ultima_tecla || aperta) ultima_tecla = agora;
    if (engolir) { if (!aperta) engolir = 0; return 0; }
    if (apagada && aperta) { apagada = 0; engolir = 1; brilho_aplicar(); return 0; }
    if (!apagada && TEMPOS[apaga] && agora - ultima_tecla > TEMPOS[apaga] * 60000000LL) {
        apagada = 1;
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
        if (lcd_modo) lcd_dormir(1);
    }
    return m;
}
static int ler_tecla_crua(void) {
    static int cru, estavel, solto; static int64_t desde;
    int m = teclas(); int64_t agora = esp_timer_get_time();
    if (!solto) { if (m & 0x2000) return 0; solto = 1; }
    if (m != cru) { cru = m; return 0; } // espera repetir
    if (m != estavel) {
        estavel = m; desde = agora;
        if (m && !apagada && !usa_lupa && (m == mapa[MAIS] || m == mapa[MENOS])) { brilho_mudar(brilho + (m == mapa[MAIS] ? 1 : -1)); return 0; }
        return m;
    }
    int dur = (agora - desde) / 1000;
    if (m && !(m & (m - 1)) && (mapa[LIGA] ? m == mapa[LIGA] && dur > 2000 : dur > 4000)) desligar();
    return 0;
}
static void aprender(void) {
    static const char *nome[] = {"CIMA", "BAIXO", "ESQUERDA", "DIREITA", "OK", "VOLTAR", "MARCAR", "MENU", "LUPA +", "LUPA -", "AJUSTES", "LIGAR"};
    for (int i = 0; i < LIGA; i++) { // o botao de ligar ja e conhecido
        if (mapa[i]) continue;
        ret(0, 0, 240, 320, PRETO);
        texto(12, 90, "APERTE A TECLA", 2, BRANCO, PRETO);
        texto(12, 130, nome[i], 4, VERDE, PRETO);
        if (i == MARCAR) texto(12, 200, "(BOTÃO DO ALFINETE)", 1, BRANCO, PRETO);
        if (i == MENU) texto(12, 200, "(BOTÃO DA FOLHA)", 1, BRANCO, PRETO);
        while (teclas()) vTaskDelay(20);
        int m = 0;
        while (!m) {
            vTaskDelay(15); m = ler_tecla() & ~0x2000; // o botao de ligar nao serve
            if (m & (m - 1)) m = 0;
            for (int j = 0; j < i; j++) if (m == mapa[j]) m = 0;
        }
        mapa[i] = m;
    }
}
static int bateria_mv(void) { // tensao no pino, sem o divisor
    int soma = 0, v = 0, mv = 0;
    for (int i = 0; i < 16; i++) { adc_oneshot_read(adc, ADC_CHANNEL_1, &v); soma += v; }
    adc_cali_raw_to_voltage(cali, soma / 16, &mv);
    return mv;
}
// carga estimada de uma celula de litio
// fator do divisor da placa, em milesimos; 1500 e estimativa ate calibrar com a bateria cheia
static int bat_fator = 1500;
static int bateria_volts(void) { return bateria_mv() * bat_fator / 1000; } // mV na bateria
static int p0_ler(void) { // portas P0 do expansor; 0 se a leitura falhar
    uint8_t reg = 0, v;
    return i2c_master_write_read_device(I2C_NUM_0, 0x58, &reg, 1, &v, 1, 50) ? 0 : v;
}
static int cabo(void) { return (p0_ler() & 0x80) != 0; }
static int carregando(void) { return (p0_ler() & 0xC0) == 0x80; }
static int pct_da_tensao(int v) {
    static const int mv[] = {3300, 3600, 3700, 3750, 3800, 3900, 4000, 4150};
    static const int pc[] = {0, 8, 18, 30, 45, 65, 80, 100};
    if (v <= mv[0]) return 0;
    for (int i = 1; i < 8; i++)
        if (v < mv[i]) return pc[i - 1] + (v - mv[i - 1]) * (pc[i] - pc[i - 1]) / (mv[i] - mv[i - 1]);
    return 100;
}
static void ajuste_salvar(const char *nome, int v);
// Com o carregador a tensao sobe na hora, sem a carga ter mudado. O aparelho aprende de quanto e esse
// salto (na hora em que o cabo entra) e desconta enquanto carrega; o numero mostrado anda devagar.
static int bat_delta = 150; // mV a descontar enquanto carrega
static int bateria_pct(void) {
    static int mostrado = -1, tinha_cabo = -1, v_sem, espera;
    static int64_t passo, lido;
    int64_t agora = esp_timer_get_time();
    if (mostrado >= 0 && agora - lido < 900000) return mostrado; // no maximo uma leitura por segundo
    int parado = mostrado >= 0 && agora - lido > 60000000; // ninguem perguntou por um minuto: o numero envelheceu
    int v = bateria_volts(), p0 = p0_ler();
    if (!p0 && mostrado < 0) return pct_da_tensao(v); // expansor nao respondeu: nao parte de um valor errado
    lido = agora;
    int tem_cabo = (p0 & 0x80) != 0, carga = (p0 & 0xC0) == 0x80;
    if (tinha_cabo == 0 && tem_cabo && carga && v_sem > 3000) { // o cabo acabou de entrar: mede o salto
        int salto = v - v_sem;
        if (salto >= 30 && salto <= 500) {
            int novo = (bat_delta * 3 + salto) / 4;
            if (abs(novo - bat_delta) >= 10) ajuste_salvar("batdelta", novo);
            bat_delta = novo;
        }
    }
    if (!tem_cabo) { v_sem = v; espera = 0; tinha_cabo = 0; }
    else if (carga || ++espera >= 5) tinha_cabo = 1; // o aviso de "carregando" pode demorar um instante
    // perto do fim da carga a corrente cai e o salto some: o desconto vai a zero em 4,2 V
    int desconto = !carga ? 0 : v >= 4200 ? 0 : v <= 3800 ? bat_delta : bat_delta * (4200 - v) / 400;
    int alvo = tem_cabo && !carga ? 100 : pct_da_tensao(v - desconto); // cabo sem carregar = cheia
    if (mostrado < 0 || parado) { mostrado = alvo; passo = agora; return mostrado; }
    int64_t periodo = carga ? 20000000 : 10000000; // 1% por periodo
    int n = (int)((agora - passo) / periodo);
    if (n > 0) {
        passo = agora;
        if (alvo > mostrado) mostrado = alvo - mostrado > n ? mostrado + n : alvo;
        else if (alvo < mostrado && !carga) mostrado = mostrado - alvo > n ? mostrado - n : alvo; // carregando, o numero nao desce
    }
    return mostrado;
}
static int e(int m, int tecla) { return m && m == mapa[tecla]; }
// ---- visual: faixa de cima, cabecalho das telas e itens de menu
static uint16_t faixa(void) { return tema ? 0xCE59 : 0x2124; } // cinza da barra de cima
static uint16_t sobre(void) { return tema ? 0xFFFF : 0x0000; } // letra por cima da cor de destaque
static void cabecalho(const char *fmt, ...) { // titulo centrado com um traco embaixo (y 24 a 47)
    char s[32]; va_list a; va_start(a, fmt); vsnprintf(s, sizeof s, fmt, a); va_end(a);
    int n = 0;
    for (const char *c = s; *c; c++) n += (*c & 0xC0) != 0x80;
    if (n > 20) n = 20;
    int x = 120 - n * 6;
    ret(0, 24, 240, 1, PRETO);
    texto(x, 25, s, 2, VERDE, PRETO);
    ret(0, 25, x, 20, PRETO); ret(x + n * 12, 25, 240 - x - n * 12, 20, PRETO);
    ret(0, 45, 240, 1, PRETO); ret(0, 46, 240, 2, VERDE);
}
static void item(int y, int alt, const char *s, int sel) { // linha de menu; a escolhida fica numa faixa cheia
    uint16_t c = sel ? VERDE : PRETO;
    int n = 0, topo = y - (alt - 20) / 2;
    for (const char *k = s; *k; k++) n += (*k & 0xC0) != 0x80;
    if (n > 19) n = 19;
    ret(0, topo, 240, y - topo, c); ret(0, y + 20, 240, topo + alt - y - 20, c);
    ret(0, y, 12, 20, c);
    if (sel) texto(12, y, s, 2, sobre(), pintar(VERDE)); else texto(12, y, s, 2, BRANCO, PRETO);
    ret(12 + n * 12, y, 228 - n * 12, 20, c);
}
static void barra(void) {
    barra_em_uso = 1; barra_em = esp_timer_get_time(); // quem ja desenha a barra por conta propria adia a renovacao
    char s[44], t[24]; gps_t g = gps_ler();
    uint16_t bg = faixa(), fg = tema ? 0x0000 : 0xFFFF, dest = pintar(VERDE);
    ret(0, 0, 240, 2, bg); ret(0, 12, 240, 1, bg); ret(0, 23, 240, 1, bg);
    // linha 1: satelites, precisao e, a direita, data e hora
    snprintf(s, sizeof s, " %2d SAT ", g.sats > 99 ? 99 : g.sats);
    texto(0, 2, s, 1, g.fix ? dest : fg, bg);
    if (g.fix) snprintf(t, sizeof t, "+-%.1f M", g.hdop * 2.5); else snprintf(t, sizeof t, "SEM SINAL");
    snprintf(s, sizeof s, " %-10.10s", t);
    texto(48, 2, s, 1, fg, bg);
    snprintf(t, sizeof t, "%02d/%02d/%02d %02d:%02d", g.d, g.mes, g.ano, g.h, g.min);
    snprintf(s, sizeof s, "%20.20s ", t);
    texto(114, 2, s, 1, fg, bg);
    // linha 2: nivel do sinal, de 0 (sem posicao) a 5; para medir, o ideal e 3 ou mais
    int nivel = !g.fix ? 0 : g.hdop < 1 ? 5 : g.hdop < 1.5 ? 4 : g.hdop < 2.5 ? 3 : g.hdop < 4 ? 2 : 1;
    ret(0, 13, 2, 10, bg);
    for (int i = 0; i < 5; i++) {
        ret(2 + i * 6, 13, 4, 8 - 2 * i, bg);
        ret(2 + i * 6, 21 - 2 * i, 4, 2 + 2 * i, i < nivel ? VERDE : tema ? 0x9CF3 : 0x5AEB);
        ret(6 + i * 6, 13, 2, 10, bg);
    }
    ret(32, 13, 4, 10, bg);
    snprintf(s, sizeof s, "SINAL %d/5           ", nivel);
    texto(36, 13, s, 1, nivel >= 3 ? dest : fg, bg); // 20 letras: vai ate x=156
    // bateria: desenho e numero
    int pct = bateria_pct(), carga = carregando();
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    uint16_t cb = carga ? dest : pct > 20 ? fg : 0xF800;
    if (bat_modo == 2) { ret(156, 13, 84, 10, bg); return; }
    int w = pct * 14 / 100;
    ret(156, 13, 2, 10, bg); ret(158, 13, 18, 1, bg); ret(158, 22, 18, 1, bg); ret(176, 13, 4, 10, bg);
    ret(158, 14, 16, 1, BRANCO); ret(158, 21, 16, 1, BRANCO); ret(158, 15, 1, 6, BRANCO); ret(173, 15, 1, 6, BRANCO);
    ret(174, 14, 2, 2, bg); ret(174, 16, 2, 4, BRANCO); ret(174, 20, 2, 2, bg);
    ret(159, 15, w, 6, carga ? VERDE : pct > 20 ? BRANCO : VERMELHO); ret(159 + w, 15, 14 - w, 6, bg);
    if (bat_modo == 0) snprintf(t, sizeof t, "%d%%%s", pct, carga ? " +" : ""); else snprintf(t, sizeof t, "%dMV%s", bateria_volts(), carga ? " +" : "");
    snprintf(s, sizeof s, "%-10.10s", t);
    texto(180, 13, s, 1, cb, bg);
}
static void coord(int y, const char *rotulo, double v, char pos, char neg) {
    char s[24], h = v < 0 ? neg : pos; double a = fabs(v);
    if (formato == 1) a = llround(a * 600000) / 600000.0;
    if (formato == 2) a = llround(a * 36000) / 36000.0 + 1e-9;
    int g = (int)a; double min = (a - g) * 60;
    if (formato == 0) snprintf(s, sizeof s, "%s %11.6f %c", rotulo, a, h);
    else if (formato == 1) snprintf(s, sizeof s, "%s %3d°%07.4f %c", rotulo, g, min, h);
    else snprintf(s, sizeof s, "%s %3d°%02d'%04.1f\"%c", rotulo, g, (int)min, (min - (int)min) * 60, h);
    texto(6, y, s, 2, BRANCO, PRETO);
}
// uso de cada nucleo em %, recalculado no maximo uma vez por segundo
static void uso_cpu(int uso[2]) {
    static uint32_t antes[2]; static int64_t t_antes; static int u[2];
    int64_t agora = esp_timer_get_time();
    if (agora - t_antes >= 1000000) {
        for (int c = 0; c < 2; c++) {
            uint32_t ocioso = ulTaskGetIdleRunTimeCounterForCore(c);
            if (t_antes) { int v = 100 - (int)((uint64_t)(uint32_t)(ocioso - antes[c]) * 100 / (agora - t_antes)); u[c] = v < 0 ? 0 : v > 100 ? 100 : v; }
            antes[c] = ocioso;
        }
        t_antes = agora;
    }
    uso[0] = u[0]; uso[1] = u[1];
}
static int temp_max; // maior leitura desde que ligou
static int temperatura(void) { // do proprio chip, nao do ambiente
    static temperature_sensor_handle_t h; static int falhou; float c = 0;
    if (!h && !falhou) {
        temperature_sensor_config_t cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
        falhou = temperature_sensor_install(&cfg, &h) || temperature_sensor_enable(h);
    }
    if (!falhou) temperature_sensor_get_celsius(h, &c);
    if ((int)c > temp_max) temp_max = (int)c;
    return (int)c;
}
static void barrinha(int y, const char *nome, int pct) {
    char s[8];
    pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
    texto(6, y, nome, 1, BRANCO, PRETO);
    ret(66, y + 1, pct * 130 / 100, 8, pct > 85 ? VERMELHO : VERDE);
    ret(66 + pct * 130 / 100, y + 1, 130 - pct * 130 / 100, 8, AZUL);
    snprintf(s, sizeof s, "%3d%% ", pct);
    texto(202, y, s, 1, BRANCO, PRETO);
}
static int uso_dados(void) { int p = pontos.n * 100 / MAXP, a = areas.n * 100 / MAXA, f = formas.n * 100 / MAXV; return p > a ? (p > f ? p : f) : a > f ? a : f; }
static int ram_total(void) { return heap_caps_get_total_size(MALLOC_CAP_DEFAULT) / 1024; }
static void rodape(void) {
    int uso[2]; uso_cpu(uso);
    barrinha(248, "MEMÓRIA", uso_dados());
    barrinha(264, "RAM", (ram_total() - (int)(esp_get_free_heap_size() / 1024)) * 100 / ram_total());
    barrinha(280, "PROCESS.", (uso[0] + uso[1]) / 2);
    char s[32]; snprintf(s, sizeof s, "TEMPERATURA DO CHIP %d°C  ", temperatura());
    texto(6, 298, s, 1, BRANCO, PRETO);
}
static void marcar(void);
static void tela_salvos(void);
static void tela_ajustes(void);
// devolve 1 se saiu pelo alfinete (menu de medir), 0 pelos outros botoes
static int tela_gps(int do_menu) { // no inicio, VOLTAR nao faz nada
    ret(0, 0, 240, 320, PRETO);
    int64_t ult = 0; int tinha = -1;
    for (;;) {
        int m = ler_tecla();
        if (e(m, MARCAR)) return 1;
        if (e(m, MENU)) { tela_salvos(); ret(0, 0, 240, 320, PRETO); tinha = -1; ult = 0; continue; }
        if (e(m, AJUSTE)) return 0;
        if (e(m, OK) || (do_menu && e(m, VOLTAR))) return do_menu; // volta ao menu de onde veio
        if (esp_timer_get_time() - ult > 500000) {
            ult = esp_timer_get_time();
            barra();
            rodape();
            gps_t g = gps_ler();
            coord(36, "LON", g.lon, 'E', 'W');
            coord(64, "LAT", g.lat, 'N', 'S');
            char s[40]; snprintf(s, sizeof s, "ALT %9.1f M ", g.alt);
            texto(6, 92, s, 2, BRANCO, PRETO);
            if (!g.bytes) snprintf(s, sizeof s, "RECEPTOR GPS SEM RESPOSTA   ");
            else snprintf(s, sizeof s, "À VISTA %2d  EM USO %2d  FORÇA %2d DB ", g.vistos, g.sats, g.sinal);
            texto(6, 124, s, 1, !g.bytes ? VERMELHO : VERDE, PRETO);
            // satelites a vista por sistema (EUA, China, Russia, Europa)
            snprintf(s, sizeof s, "GPS %d  BEIDOU %d  GLONASS %d  GAL %d  ", g.v[0], g.v[1], g.v[2], g.v[3]);
            texto(6, 234, s, 1, BRANCO, PRETO);
            texto(6, 136, g.antena == 2 ? "ANTENA DESLIGADA" : g.antena > 2 ? "ANTENA EM CURTO " : "                ", 1, VERMELHO, PRETO);
            if (g.fix != tinha) {
                tinha = g.fix;
                ret(0, 150, 240, 80, PRETO);
                if (!g.fix) {
                    texto(6, 150, "ATENÇÃO:", 3, VERMELHO, PRETO);
                    texto(6, 190, "VÁ PARA UM LOCAL ABERTO", 1, BRANCO, PRETO);
                    texto(6, 204, "PARA RECEBER OS SATÉLITES", 1, BRANCO, PRETO);
                }
            }
        }
        vTaskDelay(15);
    }
}
// valores crus, para confirmar na placa o que ainda tem (?) no manual
static void cobrinha(void) {
    enum { L = 24, A = 28, C = 10 };
    static int16_t corpo[L * A];
    int tam = 3, dir = DIR, nova = DIR, x = 10, y = 14, comida, pontos = 0;
    for (int i = 0; i < tam; i++) corpo[i] = y * L + x - i;
    comida = 5 * L + 5;
    ret(0, 0, 240, 320, PRETO);
    ret(0, 38, 240, 2, BRANCO);
    texto(150, 24, "VOLTAR: SAIR", 1, BRANCO, PRETO);
    ret(comida % L * C, 40 + comida / L * C, C - 1, C - 1, VERMELHO);
    int64_t passo = 0;
    for (;;) {
        int m = ler_tecla();
        if (e(m, VOLTAR)) return;
        if (m == mapa[CIMA] && dir != BAIXO) nova = CIMA;
        if (m == mapa[BAIXO] && dir != CIMA) nova = BAIXO;
        if (m == mapa[ESQ] && dir != DIR) nova = ESQ;
        if (m == mapa[DIR] && dir != ESQ) nova = DIR;
        if (esp_timer_get_time() - passo < 180000) { vTaskDelay(10); continue; }
        passo = esp_timer_get_time();
        dir = nova;
        x += dir == DIR ? 1 : dir == ESQ ? -1 : 0;
        y += dir == BAIXO ? 1 : dir == CIMA ? -1 : 0;
        int p = y * L + x, bateu = x < 0 || x >= L || y < 0 || y >= A;
        for (int i = 0; i < tam - 1; i++) bateu |= corpo[i] == p;
        if (bateu) break;
        int comeu = p == comida;
        if (!comeu) { int f = corpo[tam - 1]; ret(f % L * C, 40 + f / L * C, C - 1, C - 1, PRETO); }
        else { tam++; pontos++; }
        if (tam >= L * A) break;
        memmove(corpo + 1, corpo, (tam - 1) * sizeof *corpo);
        corpo[0] = p;
        ret(x * C, 40 + y * C, C - 1, C - 1, VERDE);
        if (comeu) {
            int livre;
            do {
                comida = esp_random() % (L * A); livre = 1;
                for (int i = 0; i < tam; i++) livre &= corpo[i] != comida;
            } while (!livre);
            ret(comida % L * C, 40 + comida / L * C, C - 1, C - 1, VERMELHO);
        }
        char s[20]; snprintf(s, sizeof s, "PONTOS %d", pontos);
        texto(6, 12, s, 2, BRANCO, PRETO);
    }
    texto(30, 140, "FIM DE JOGO", 3, AMARELO, PRETO);
    texto(48, 180, "APERTE OK", 2, BRANCO, PRETO);
    for (int m = 0; !e(m, OK) && !e(m, VOLTAR); m = ler_tecla()) vTaskDelay(20);
}

/* ---------- medicao e pontos ---------- */
#define RAD 0.017453292519943295
// metros a leste (x) e ao norte (y) de o ate p
static void em_metros(pos_t o, pos_t p, double *x, double *y) {
    static double lat, c = 1; // a area usa sempre a mesma origem
    if (o.lat != lat) { lat = o.lat; c = cos(lat * RAD); }
    *x = (p.lon - o.lon) * 111320.0 * c;
    *y = (p.lat - o.lat) * 110574.0;
}
static double dist(pos_t a, pos_t b) { double x, y; em_metros(a, b, &x, &y); return hypot(x, y); }
static double area_m2(const pos_t *v, int n) { // formula do cadarco
    double soma = 0, x1, y1, x2, y2;
    for (int i = 0; i < n; i++) {
        em_metros(v[0], v[i], &x1, &y1); em_metros(v[0], v[(i + 1) % n], &x2, &y2);
        soma += x1 * y2 - x2 * y1;
    }
    return fabs(soma) / 2;
}
static void linha_txt(int y, uint16_t cor, const char *fmt, ...) {
    char s[32]; va_list a; va_start(a, fmt); vsnprintf(s, sizeof s, fmt, a); va_end(a);
    int n = 0;
    for (const char *c = s; *c; c++) n += (*c & 0xC0) != 0x80; // conta letras, nao bytes
    texto(6, y, s, 2, cor, PRETO);
    if (6 + n * 12 < 240) ret(6 + n * 12, y, 234 - n * 12, 20, PRETO);
}
static int gps_bom(gps_t g) { return g.fix && g.hdop < 4; }
static int rumo_vale(gps_t g) { return g.fix && g.rumo_em && esp_timer_get_time() - g.rumo_em < 3000000; }
static const char *const RUMOS[] = {"N", "NE", "L", "SE", "S", "SO", "O", "NO"};

#define CHEIO "CHEIO! APAGUE ALGO"
static int areas_salvar(void) { return dados_salvar(); }
static void aviso(const char *t, uint16_t cor);
static int area_guardar(const pos_t *v, int n, double per, int modo) { // 1 se nada ficou por salvar
    if (n < (modo == 2 ? 2 : 3)) return 1; // modo 2 = so distancia: nao fecha a figura
    if (areas.n >= MAXA) { aviso(CHEIO, VERMELHO); return 0; }
    gps_t g = gps_ler();
    forma_por(areas.n, v, n); // o desenho, para ver depois em Meus dados
    areas.a[areas.n++] = (area_t){modo == 2 ? 0 : area_m2(v, n), modo == 2 ? per : per + dist(v[n - 1], v[0]), n, g.ano, modo, g.d, g.mes, g.h, g.min};
    if (!areas_salvar()) {
        areas.n--; formas.n -= formas.nv[areas.n]; formas.nv[areas.n] = 0;
        aviso("ERRO AO SALVAR", VERMELHO); return 0;
    }
    return 1;
}
#define NCAM 8000 // pontos de uma caminhada (ate 128 KB de RAM)
static int ncam; // quantos couberam desta vez; ao encher, a caminhada e afinada
static pos_t *v; // alocado so na hora de medir, para o Wi-Fi ter memoria
static int med_n, med_modo; static double med_per; // medicao em andamento
static int medicao_guardar(void) { // tambem chamada antes de desligar
    if (!v || !area_guardar(v, med_n, med_per, med_modo)) return !med_n;
    med_n = 0;
    return 1;
}
// mapinha do que esta sendo medido, norte para cima
#define MAPA_X 6
static int mapa_y = 150, mapa_a = 116;
#define MAPA_L 228
static void linha(int x0, int y0, int x1, int y1, uint16_t cor) {
    x0 = x0 < 0 ? 0 : x0 > 238 ? 238 : x0; x1 = x1 < 0 ? 0 : x1 > 238 ? 238 : x1;
    y0 = y0 < 0 ? 0 : y0 > 318 ? 318 : y0; y1 = y1 < 0 ? 0 : y1 > 318 ? 318 : y1;
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (;;) {
        ret(x0, y0, 2, 2, cor);
        if (x0 == x1 && y0 == y1) return;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}
static void elipse(int cx, int cy, int a, int b, double giro, uint16_t cor);
// seta a partir do centro; 0 grau aponta para o alto da tela, crescendo no sentido do relogio
static void seta(int cx, int cy, int r, double graus, uint16_t cor) {
    double a = graus * RAD, s = sin(a), c = cos(a);
    int px = cx + (int)lround(r * s), py = cy - (int)lround(r * c);
    linha(cx - (int)lround(r * 0.6 * s), cy + (int)lround(r * 0.6 * c), px, py, cor);
    for (int k = -1; k <= 1; k += 2) {
        double b = a + k * 2.6; // as duas abas da ponta
        linha(px, py, px + (int)lround(r * 0.45 * sin(b)), py - (int)lround(r * 0.45 * cos(b)), cor);
    }
}
// na tela IR ATE: para que lado virar (alto da tela = para onde a pessoa esta andando)
static void seta_alvo(int vale, int fix, double graus) {
    ret(70, 152, 100, 96, PRETO);
    elipse(120, 200, 44, 44, 0, vale ? VERDE : BRANCO);
    if (vale) seta(120, 200, 34, graus, AMARELO);
    else texto(108, 195, fix ? "ANDE" : "----", 1, BRANCO, PRETO);
    texto(6, 266, vale ? "SIGA A SETA                       " : "ANDE: A SETA MOSTRA O CAMINHO     ", 1, BRANCO, PRETO);
}
// bussola pelo GPS: as letras giram e o alto da tela e para onde a pessoa anda
static void bussola_desenhar(int rumo, int vale, int tem) {
    ret(30, 82, 180, 180, PRETO);
    elipse(120, 172, 80, 80, 0, vale ? VERDE : BRANCO);
    static const char *const pc[] = {"N", "L", "S", "O"};
    if (tem)
        for (int k = 0; k < 4; k++) {
            double a = (k * 90 - rumo) * RAD;
            texto(120 + (int)lround(62 * sin(a)) - 6, 172 - (int)lround(62 * cos(a)) - 10, pc[k], 2, k ? BRANCO : VERMELHO, PRETO);
        }
    seta(120, 172, 40, 0, vale ? AMARELO : BRANCO);
}
static void mapinha(const pos_t *v, int n, int cantos, int fechar) {
    ret(MAPA_X - 2, mapa_y - 2, MAPA_L + 6, mapa_a + 6, PRETO);
    if (!n) { texto(48, mapa_y + 50, "O DESENHO APARECE AQUI", 1, BRANCO, PRETO); return; }
    double x, y, x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    for (int i = 1; i < n; i++) {
        em_metros(v[0], v[i], &x, &y);
        x0 = fmin(x0, x); x1 = fmax(x1, x); y0 = fmin(y0, y); y1 = fmax(y1, y);
    }
    // no minimo 20 m de lado, para o ruido do GPS nao virar um desenho enorme
    double esc = fmin((MAPA_L - 8) / fmax(x1 - x0, 20), (mapa_a - 8) / fmax(y1 - y0, 20));
    double cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
    int passo = n / 250 + 1, ax = 0, ay = 0, px0 = 0, py0 = 0;
    for (int i = 0; ; i += passo) {
        if (i > n - 1) i = n - 1;
        em_metros(v[0], v[i], &x, &y);
        int px = MAPA_X + MAPA_L / 2 + (int)((x - cx) * esc), py = mapa_y + mapa_a / 2 - (int)((y - cy) * esc);
        if (!i) { px0 = px; py0 = py; }
        else linha(ax, ay, px, py, VERDE);
        if (cantos) ret(px - 2, py - 2, 5, 5, BRANCO);
        ax = px; ay = py;
        if (i == n - 1) break;
    }
    if (n > 2 && fechar) linha(ax, ay, px0, py0, AMARELO); // fechamento
    ret(px0 - 2, py0 - 2, 6, 6, VERMELHO);            // inicio
    ret(ax - 2, ay - 2, 5, 5, BRANCO);                // ultimo ponto
}
// devolve 1 se a medicao acabou (salva ou apagada), 0 para continuar medindo
static int fim_da_medicao(int n) {
    if (n < (med_modo == 2 ? 2 : 3)) { med_n = 0; return 1; } // ainda nao ha o que salvar
    ret(0, 0, 240, 320, PRETO); barra();
    linha_txt(60, AMARELO, "SALVAR MEDIÇÃO?");
    linha_txt(120, VERDE, "OK: SALVAR");
    linha_txt(160, VERMELHO, "DIREITA: APAGAR");
    linha_txt(200, BRANCO, "VOLTAR: CONTINUAR");
    for (;;) {
        int m = ler_tecla();
        if (m && m == mapa[OK]) { // se falhar, continua com a medicao
            if (!medicao_guardar()) return 0;
            aviso("MEDIÇÃO SALVA", VERDE); return 1;
        }
        if (m && m == mapa[DIR]) { med_n = 0; return 1; }
        if (e(m, VOLTAR) || e(m, ESQ)) return 0;
        vTaskDelay(20);
    }
}
static void ajuste_salvar(const char *nome, int v);
// antes de andar: escolher o passo, vendo quanto cabe; 0 = desistiu
static int escolher_passo(void) {
    int antes = passo_m;
    ret(0, 0, 240, 320, PRETO); barra();
    cabecalho("GRAVAR A CADA");
    linha_txt(180, BRANCO, "CIMA/BAIXO: 1 M");
    linha_txt(204, BRANCO, "LADOS: 10 M");
    linha_txt(250, VERDE, "OK: COMEÇAR");
    linha_txt(296, BRANCO, "VOLTAR: SAIR");
    for (;;) {
        linha_txt(80, VERDE, "%d M", passo_m);
        linha_txt(120, BRANCO, "CABE %.1f KM", ncam * passo_m / 1000.0);
        int m;
        { int t_ = 0; do { vTaskDelay(20); m = ler_tecla(); if (++t_ % 50 == 0) barra(); } while (!m); }
        if (e(m, VOLTAR)) { passo_m = antes; return 0; }
        if (m == mapa[OK]) { if (passo_m != antes) ajuste_salvar("passo", passo_m); return 1; }
        passo_m += m == mapa[CIMA] ? 1 : m == mapa[BAIXO] ? -1 : m == mapa[DIR] ? 10 : m == mapa[ESQ] ? -10 : 0;
        passo_m = passo_m < 1 ? 1 : passo_m > 200 ? 200 : passo_m;
    }
}
// a memoria da caminhada encheu: salva o que foi medido e avisa; 0 se nao conseguiu salvar
static int caminhada_cheia(void) {
    double ha = med_modo == 2 ? 0 : area_m2(v, med_n) / 10000, dist_m = med_per;
    if (!medicao_guardar()) return 0;
    som_ok();
    ret(0, 0, 240, 320, PRETO); barra();
    linha_txt(60, AMARELO, "MEMÓRIA CHEIA");
    linha_txt(100, VERDE, "CAMINHADA SALVA");
    if (med_modo != 2) linha_txt(150, BRANCO, "%.4f HA", ha);
    linha_txt(176, BRANCO, "ANDOU %.0f M", dist_m);
    linha_txt(240, BRANCO, "COMECE OUTRA");
    linha_txt(296, BRANCO, "OK: SAIR");
    while (teclas()) vTaskDelay(20);
    for (int m = 0; !e(m, OK) && !e(m, VOLTAR); m = ler_tecla()) vTaskDelay(20);
    return 1;
}
static void medir_tela(int modo) { // 0 area andando, 1 area por cantos, 2 distancia andando
    int por_cantos = modo == 1, so_dist = modo == 2;
    int desenhado = -1;
    int n = 0, rodando = !por_cantos; double per = 0; int64_t ult = 0; int cheia = 0;
    ret(0, 0, 240, 320, PRETO);
    if (areas.n >= MAXA) { aviso(CHEIO, VERMELHO); return; } // nao comeca o que nao da para salvar
    if (!v) { // usa o maior pedaco livre, deixando folga para o resto
        size_t livre = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
        ncam = livre > 24000 ? (livre - 24000) / sizeof *v : 0;
        if (ncam > NCAM) ncam = NCAM;
        ncam &= ~1;
        if (ncam < 500 || !(v = malloc(ncam * sizeof *v))) { aviso("SEM MEMÓRIA", VERMELHO); return; } // nao comeca
    }
    med_n = 0; med_per = 0; med_modo = modo;
    if (!por_cantos && !escolher_passo()) return;
    ret(0, 0, 240, 320, PRETO);
    for (;;) {
        int m = ler_tecla(); gps_t g = gps_ler(); pos_t aqui = {g.lat, g.lon};
        if (e(m, ESQ) || e(m, VOLTAR)) {
            if (fim_da_medicao(n)) return;
            ret(0, 0, 240, 320, PRETO); ult = 0; desenhado = -1; continue;
        }
        if (m && m == mapa[BAIXO]) { // zerar: pergunta antes
            if (fim_da_medicao(n)) { n = 0; per = 0; cheia = 0; rodando = !por_cantos; }
            ret(0, 0, 240, 320, PRETO); ult = 0; desenhado = -1; continue;
        }
        if (m && m == mapa[OK]) {
            if (!por_cantos) rodando = !rodando; // pausa / continua
            else if (!gps_bom(g)) { aviso("SEM SINAL BOM", VERMELHO); ret(0, 0, 240, 320, PRETO); ult = 0; desenhado = -1; }
            else if (n < ncam) { if (n) per += dist(v[n - 1], aqui); v[n++] = aqui; }
        }
        if (rodando && gps_bom(g) && n < ncam && (!n || dist(v[n - 1], aqui) >= passo_m)) {
            if (n) per += dist(v[n - 1], aqui);
            v[n++] = aqui;
        }
        med_n = n; med_per = per;
        if (n == ncam && !cheia) { // salva sozinho; se falhar, para de gravar e a pessoa decide
            cheia = 1; rodando = 0;
            if (caminhada_cheia()) return;
            ret(0, 0, 240, 320, PRETO); ult = 0; desenhado = -1;
        }
        if (esp_timer_get_time() - ult > 500000) {
            ult = esp_timer_get_time();
            barra();
            if (so_dist) {
                cabecalho("DISTÂNCIA ANDANDO");
                linha_txt(48, VERDE, "ANDOU %.0f M", per);
                linha_txt(68, BRANCO, "%.3f KM", per / 1000);
                linha_txt(88, BRANCO, "EM RETA %.0f M", n ? dist(v[0], v[n - 1]) : 0.0);
                linha_txt(108, BRANCO, "PONTOS %d", n);
            } else {
                double a = n > 2 ? area_m2(v, n) : 0, fecha = n > 2 ? dist(v[n - 1], v[0]) : 0;
                cabecalho(por_cantos ? "ÁREA POR CANTOS" : "ÁREA ANDANDO");
                linha_txt(48, BRANCO, "%.4f HA", a / 10000);
                linha_txt(68, BRANCO, "%.3f ALQ GO", a / 48400);
                if (preco) linha_txt(88, VERDE, "R$ %.2f", a / 10000 * preco);
                else linha_txt(88, BRANCO, "%.0f M2", a);
                linha_txt(108, BRANCO, "PERÍMETRO %.0f M", per + fecha);
                if (por_cantos) linha_txt(128, BRANCO, "CANTOS %d", n);
                else linha_txt(128, BRANCO, "ANDOU %.0f M", per);
            }
            if (n != desenhado) { desenhado = n; mapinha(v, n, por_cantos, !so_dist); }
            linha_txt(270, gps_bom(g) ? VERDE : VERMELHO, !por_cantos && !rodando ? "PAUSADO  OK:SEGUIR" :
                      !gps_bom(g) ? "SINAL FRACO" : por_cantos ? "OK: MARCA CANTO" : "GRAVANDO  OK:PAUSA");
            texto(6, 298, "BAIXO: ZERAR     VOLTAR: SAIR", 1, BRANCO, PRETO);
        }
        vTaskDelay(15);
    }
}
static void medir(int por_cantos) {
    medir_tela(por_cantos);
    if (!med_n) { free(v); v = NULL; } // devolve a memoria para o Wi-Fi e o modo USB
}

// os pontos e areas ficam numa parte livre da flash, fora da tabela de particoes (ver dados.c)
static const esp_partition_t *part_dados;
int flash_ler(size_t onde, void *b, size_t n) { return !part_dados || esp_partition_read(part_dados, onde, b, n); }
int flash_apagar(size_t onde, size_t n) { return !part_dados || esp_partition_erase_range(part_dados, onde, n); }
int flash_gravar(size_t onde, const void *b, size_t n) { return !part_dados || esp_partition_write(part_dados, onde, b, n); }
// ate a 5.13 os pontos ficavam na nvs; sao copiados uma vez e o original permanece
static void dados_antigos(nvs_handle_t h) {
    static struct { int n; pos_t p[50]; } p;
    static struct { int n; area_t a[40]; } a;
    static char n[50][TAMI];
    uint64_t fig = 0; size_t tam = sizeof p;
    if (!nvs_get_blob(h, "pontos", &p, &tam) && tam == sizeof p && p.n >= 0 && p.n <= 50) {
        tam = sizeof n;
        if (nvs_get_blob(h, "nomes", n, &tam) || tam != sizeof n) memset(n, 0, sizeof n);
        nvs_get_u64(h, "figuras", &fig);
        for (int i = 0; i < p.n; i++) {
            n[i][TAMI - 1] = 0;
            pontos.p[i] = p.p[i]; pontos.figura[i] = (fig >> i) & 1;
            nome_por(i, n[i]);
            pontos.n = i + 1;
        }
    }
    tam = sizeof a;
    if (!nvs_get_blob(h, "areas", &a, &tam) && tam == sizeof a && a.n >= 0 && a.n <= 40) {
        memcpy(areas.a, a.a, a.n * sizeof(area_t)); areas.n = a.n;
    }
    if (pontos.n || areas.n) dados_salvar();
}
static char lista[MAXI][TAMI]; static int nlista;
static const char *LISTA_FABRICA = "COXO\nCOXO D'ÁGUA\nBEBEDOURO\nPORTEIRA\nCURRAL\nSEDE\nNASCENTE\nREPRESA\nMATA-BURRO\nCERCA\nPONTO\n";
static int pontos_salvar(void) { return dados_salvar(); }
static void pontos_abrir(void) {
    nlista = lista_ler(LISTA_FABRICA, lista);
    if (esp_partition_register_external(NULL, 0x620000, DADOS_AREA, "dados", ESP_PARTITION_TYPE_DATA, 0x40, &part_dados)) part_dados = NULL;
    int achou = dados_carregar(); // antes da nvs: os pontos nao dependem dela
    if (nvs_flash_init()) return; // nao apaga nada se a area estiver em outro formato
    nvs_handle_t h; size_t tam = 0;
    if (nvs_open("nb88", NVS_READONLY, &h)) return;
    if (!achou) dados_antigos(h);
    int32_t aj;
    if (!nvs_get_i32(h, "fuso", &aj) && aj >= -5 && aj <= -2) fuso = aj;
    if (!nvs_get_i32(h, "formato", &aj) && aj >= 0 && aj <= 2) formato = aj;
    if (!nvs_get_i32(h, "bateria", &aj) && aj >= 0 && aj <= 2) bat_modo = aj;
    if (!nvs_get_i32(h, "tema", &aj) && aj >= 0 && aj <= 1) tema = aj;
    if (!nvs_get_i32(h, "cor", &aj) && aj >= 0 && aj <= 3) destaque = aj;
    if (!nvs_get_i32(h, "batfator", &aj) && aj >= 1200 && aj <= 3000) bat_fator = aj;
    if (!nvs_get_i32(h, "batdelta", &aj) && aj >= 30 && aj <= 500) bat_delta = aj;
    if (!nvs_get_i32(h, "luznivel", &aj) && aj >= 0 && aj <= 3) luz_nivel = aj;
    if (!nvs_get_i32(h, "luzqual", &aj) && aj >= 0 && aj <= 1) luz_qual = aj;
    if (!nvs_get_i32(h, "termica", &aj) && aj >= 0 && aj <= 5) termica = aj;
    if (!nvs_get_i32(h, "lcdoff", &aj) && aj >= 0 && aj <= 1) lcd_modo = aj;
    if (!nvs_get_i32(h, "apaga", &aj) && aj >= 0 && aj <= 5) apaga = aj;
    if (!nvs_get_i32(h, "som", &aj) && aj >= 0 && aj <= 1) som = aj;
    static const int antigos[] = {1, 3, 5, 8, 10, 20, 50}; // ate a 5.14 era uma lista fixa
    if (!nvs_get_i32(h, "intervalo", &aj) && aj >= 0 && aj <= 6) passo_m = antigos[aj];
    if (!nvs_get_i32(h, "passo", &aj) && aj >= 1 && aj <= 200) passo_m = aj;
    if (!nvs_get_i32(h, "preco", &aj) && aj >= 0 && aj <= 999999) preco = aj;
    char salva[MAXI][TAMI]; int32_t q; tam = sizeof salva;
    if (!nvs_get_i32(h, "nlista", &q) && q > 0 && q <= MAXI && !nvs_get_blob(h, "lista", salva, &tam) && tam == sizeof salva) {
        memcpy(lista, salva, sizeof lista); nlista = q;
        for (int i = 0; i < MAXI; i++) lista[i][TAMI - 1] = 0;
    }
    int32_t b;
    if (!nvs_get_i32(h, "brilho", &b) && b >= 1 && b <= 5) brilho = b;
    nvs_close(h);
}
// as teclas sao aprendidas uma vez; segurar qualquer uma ao ligar refaz
static void teclas_salvar(void) {
    nvs_handle_t h;
    if (!nvs_open("nb88", NVS_READWRITE, &h)) { nvs_set_blob(h, "teclas2", mapa, sizeof mapa); nvs_commit(h); nvs_close(h); }
}
static void teclas_iniciar(void) {
    static const int fabrica[N_TECLAS] = {[CIMA] = 0x1000, [BAIXO] = 0x0040, [ESQ] = 0x0004, [DIR] = 0x0100,
        [OK] = 0x0020, [VOLTAR] = 0x0200, [MARCAR] = 0x0010, [MENU] = 0x0008, [MAIS] = 0x0400,
        [MENOS] = 0x0001, [AJUSTE] = 0x0002, [LIGA] = 0x2000};
    memcpy(mapa, fabrica, sizeof mapa);
    nvs_handle_t h; int salvo[N_TECLAS]; size_t tam = sizeof salvo;
    if (!nvs_open("nb88", NVS_READONLY, &h)) { // so existe se o usuario refez as teclas
        if (!nvs_get_blob(h, "teclas2", salvo, &tam) && tam == sizeof salvo) memcpy(mapa, salvo, sizeof mapa);
        nvs_close(h);
    }
    // OK segurado por 5 s ao ligar = aprender tudo de novo
    int64_t ini = esp_timer_get_time();
    while ((teclas() & ~0x2000) == mapa[OK] && esp_timer_get_time() - ini < 5000000) vTaskDelay(20);
    if (esp_timer_get_time() - ini >= 5000000) {
        memset(mapa, 0, sizeof mapa); aprender(); mapa[LIGA] = 1 << 13; teclas_salvar();
    }
}
static void aviso(const char *t, uint16_t cor) {
    ret(0, 130, 240, 40, PRETO); texto(12, 140, t, 2, cor, PRETO); vTaskDelay(1500);
}
// cima/baixo escolhe, OK confirma; devolve -1 se desistir
static int escolher_nome(void) {
    static int sel;
    if (sel >= nlista) sel = 0;
    ret(0, 0, 240, 320, PRETO); barra();
    cabecalho("NOME DO PONTO");
    texto(6, 286, "OK: MARCA  DIR: NOVA FIGURA", 1, BRANCO, PRETO);
    texto(6, 298, "VOLTAR: SAIR", 1, BRANCO, PRETO);
    for (;;) {
        int topo = sel / 10 * 10;
        for (int i = 0; i < 10; i++) {
            int j = topo + i;
            item(52 + i * 23, 22, j < nlista ? lista[j] : "", j == sel && j < nlista);
        }
        int m, t = 0;
        do { vTaskDelay(20); m = ler_tecla(); if (++t % 50 == 0) barra(); } while (!m);
        if (m == mapa[CIMA]) sel = (sel + nlista - 1) % nlista;
        if (m == mapa[BAIXO]) sel = (sel + 1) % nlista;
        if (m == mapa[OK] || m == mapa[MARCAR]) return sel;
        if (m == mapa[DIR]) return -2;
        if (e(m, VOLTAR) || e(m, ESQ)) return -1;
    }
}
// fica marcando um ponto atras do outro ate apertar VOLTAR
static void marcar(void) {
    int nova = 0;
    for (;;) {
        ret(0, 0, 240, 320, PRETO);
        if (pontos.n >= MAXP) { aviso(CHEIO, VERMELHO); return; }
        int k = escolher_nome();
        ret(0, 0, 240, 320, PRETO);
        if (k == -2) { nova = pontos.n > 0; if (nova) aviso("NOVA FIGURA", AMARELO); continue; }
        if (k < 0) return;
        gps_t g = gps_ler(); // posicao de onde a pessoa esta ao confirmar
        if (!gps_bom(g)) { aviso("SEM SINAL BOM", VERMELHO); continue; }
        if (!nome_por(pontos.n, lista[k])) { aviso("NOMES DEMAIS", VERMELHO); continue; }
        pontos.figura[pontos.n] = nova;
        pontos.p[pontos.n++] = (pos_t){g.lat, g.lon};
        if (!pontos_salvar()) { pontos.n--; aviso("ERRO AO SALVAR", VERMELHO); return; }
        char s[20]; snprintf(s, sizeof s, "PONTO %02d SALVO", pontos.n);
        nova = 0;
        som_ok();
        aviso(s, VERDE);
    }
}
// cima/baixo escolhe o ponto; DIREITA duas vezes apaga
static void ir_ate(void) {
    int i = 0, confirma = 0, seta_antes = -999; int64_t ult = 0;
    ret(0, 0, 240, 320, PRETO);
    for (;;) {
        int m = ler_tecla();
        if (e(m, ESQ) || e(m, OK) || e(m, VOLTAR)) return;
        if (m && pontos.n) {
            if (m == mapa[CIMA]) i = (i + 1) % pontos.n;
            if (m == mapa[BAIXO]) i = (i + pontos.n - 1) % pontos.n;
            if (m == mapa[DIR] && confirma) {
                ponto_tirar(i);
                i = 0;
                if (!pontos_salvar()) aviso("ERRO AO SALVAR", VERMELHO);
                ret(0, 26, 240, 294, PRETO); seta_antes = -999;
            }
            confirma = m == mapa[DIR] && !confirma;
            ult = 0;
        }
        if (esp_timer_get_time() - ult > 500000) {
            ult = esp_timer_get_time();
            barra();
            cabecalho("IR ATÉ UM PONTO");
            if (!pontos.n) linha_txt(100, BRANCO, "NENHUM PONTO");
            else {
                gps_t g = gps_ler(); double x, y;
                em_metros((pos_t){g.lat, g.lon}, pontos.p[i], &x, &y);
                int az = (int)(atan2(x, y) / RAD + 360.5) % 360;
                linha_txt(56, BRANCO, "PONTO %02d DE %02d", i + 1, pontos.n);
                linha_txt(80, AMARELO, "%s", nome_de(i));
                if (g.fix) {
                    linha_txt(104, VERDE, "DISTÂNCIA %.0f M", hypot(x, y));
                    linha_txt(128, VERDE, "RUMO %d° %s", az, RUMOS[(az + 22) % 360 / 45]);
                } else { linha_txt(104, VERMELHO, "SEM SINAL"); linha_txt(128, PRETO, ""); }
                int vale = rumo_vale(g), chave = !g.fix ? -2 : vale ? ((az - (int)g.rumo + 720) % 360) / 3 : -1;
                if (chave != seta_antes) { seta_antes = chave; seta_alvo(vale, g.fix, az - g.rumo); }
                char s[48];
                snprintf(s, sizeof s, "LAT %.6f  LON %.6f      ", pontos.p[i].lat, pontos.p[i].lon);
                texto(6, 252, s, 1, BRANCO, PRETO);
                texto(6, 280, confirma ? "DIREITA DE NOVO: APAGA O PONTO!  " : "DIREITA 2 VEZES: APAGAR O PONTO  ", 1, confirma ? VERMELHO : BRANCO, PRETO);
                linha_txt(296, BRANCO, "VOLTAR: SAIR");
            }
        }
        vTaskDelay(15);
    }
}

static const char *const SIS_NOME[] = {"GPS", "BEIDOU", "GLONASS", "GALILEO", "OUTROS"};
static int sat_em_uso(const ceu_t *c, int k, int prn) {
    for (int i = 0; i < c->nuso[k]; i++) if (c->uso[k][i] == prn) return 1;
    return 0;
}
// ceu visto de cima: norte no alto, borda = horizonte, centro = em cima da cabeca
static void ceu_desenhar(const ceu_t *c) {
    ret(62, 150, 116, 122, PRETO);
    texto(117, 152, "N", 1, VERMELHO, PRETO);
    elipse(120, 216, 52, 52, 0, BRANCO);
    elipse(120, 216, 26, 26, 0, AZUL);
    for (int passada = 0; passada < 2; passada++) // os usados por cima
        for (int k = 0; k < 5; k++)
            for (int i = 0; i < c->n[k]; i++) {
                sat_t s = c->s[k][i];
                int uso = sat_em_uso(c, k, s.prn);
                if (uso != passada || s.elev > 90) continue; // sem posicao no ceu: so na lista
                double r = 50.0 * (90 - s.elev) / 90, a = s.az * RAD;
                int x = 120 + (int)lround(r * sin(a)), y = 216 - (int)lround(r * cos(a));
                if (uso) ret(x - 2, y - 2, 5, 5, VERDE);
                else ret(x - 1, y - 1, 3, 3, BRANCO);
            }
}
static void tela_satelites(void) {
    int lista = 0; int64_t ult = 0;
    ret(0, 0, 240, 320, PRETO);
    for (;;) {
        int m = ler_tecla();
        if (e(m, VOLTAR) || e(m, ESQ)) return;
        if (e(m, OK) || e(m, DIR)) { lista = !lista; ret(0, 68, 240, 228, PRETO); ult = 0; }
        if (esp_timer_get_time() - ult > 1000000) {
            ult = esp_timer_get_time();
            barra();
            ceu_t c = ceu_ler(); gps_t g = gps_ler();
            if (esp_timer_get_time() - g.quando > 3000000) memset(&c, 0, sizeof c); // receptor calado: nada vale
            int vistos = 0, uso = 0;
            for (int k = 0; k < 5; k++) { vistos += c.n[k]; uso += c.nuso[k]; }
            char s[48];
            cabecalho("SATÉLITES");
            linha_txt(48, VERDE, "EM USO: %d DE %d", c.tem_gsa ? uso : g.sats, vistos);
            if (!lista) {
                texto(6, 74, "SISTEMA   À VISTA  EM USO  SINAL", 1, AMARELO, PRETO);
                for (int k = 0; k < 5; k++) {
                    snprintf(s, sizeof s, "%-9s   %2d      %2d     %2d DB ", SIS_NOME[k], c.n[k], c.nuso[k], g.f[k]);
                    texto(6, 88 + k * 12, s, 1, c.nuso[k] ? VERDE : BRANCO, PRETO);
                }
                ceu_desenhar(&c);
                texto(6, 274, c.tem_gsa ? "VERDE: EM USO    BRANCO: SÓ À VISTA   " : "O RECEPTOR NÃO INFORMOU OS EM USO     ", 1, BRANCO, PRETO);
                snprintf(s, sizeof s, "PDOP %.1f  HDOP %.1f  VDOP %.1f       ", fmin(c.pdop, 99.9), fmin(g.hdop, 99.9), fmin(c.vdop, 99.9));
                texto(6, 286, s, 1, BRANCO, PRETO);
            } else { // um por um: letra do sistema, numero e sinal; em verde com * os usados
                texto(6, 72, "VERDE COM *: EM USO   NÚMERO: SINAL DB", 1, AMARELO, PRETO);
                int q = 0;
                for (int k = 0; k < 5; k++)
                    for (int i = 0; i < c.n[k] && q < 64; i++, q++) {
                        sat_t t = c.s[k][i]; int u = sat_em_uso(&c, k, t.prn);
                        snprintf(s, sizeof s, "%c%02d %2d%c ", "GBREJ"[k], t.prn % 100, t.snr, u ? '*' : ' ');
                        texto(6 + q % 4 * 58, 86 + q / 4 * 12, s, 1, u ? VERDE : BRANCO, PRETO);
                    }
                for (; q < 64; q++) texto(6 + q % 4 * 58, 86 + q / 4 * 12, "        ", 1, BRANCO, PRETO);
                texto(6, 284, "G GPS  B BEIDOU  R GLONASS  E GALILEO ", 1, BRANCO, PRETO);
            }
            texto(6, 298, lista ? "OK: VER O CÉU        VOLTAR: SAIR" : "OK: VER UM POR UM    VOLTAR: SAIR", 1, BRANCO, PRETO);
        }
        vTaskDelay(15);
    }
}
// diferenca de altura e inclinacao entre o ponto de partida e onde a pessoa esta
static void tela_declive(void) {
    int tem_a = 0, n_alt = 0; pos_t a = {0, 0}; double alt_a = 0, alt = 0; int64_t ult = 0;
    ret(0, 0, 240, 320, PRETO);
    for (;;) {
        int m = ler_tecla(); gps_t g = gps_ler(); pos_t aqui = {g.lat, g.lon};
        if (e(m, VOLTAR) || e(m, ESQ)) return;
        if (e(m, OK)) {
            if (!gps_bom(g) || !n_alt) aviso("SEM SINAL BOM", VERMELHO);
            else { a = aqui; alt_a = alt; tem_a = 1; }
            ret(0, 24, 240, 272, PRETO); ult = 0;
        }
        if (esp_timer_get_time() - ult > 500000) {
            ult = esp_timer_get_time();
            barra();
            // media das ultimas leituras: a altitude do GPS sobe e desce sozinha
            if (gps_bom(g)) { alt = n_alt ? alt * 0.7 + g.alt * 0.3 : g.alt; n_alt = 1; }
            cabecalho("ALTURA E DECLIVE");
            linha_txt(52, BRANCO, "ALTITUDE %.1f M", alt);
            if (!tem_a) {
                linha_txt(100, BRANCO, "VÁ AO PONTO DE");
                linha_txt(124, BRANCO, "PARTIDA E APERTE OK");
            } else {
                double d = dist(a, aqui), h = alt - alt_a;
                linha_txt(90, VERDE, "DISTÂNCIA %.1f M", d);
                linha_txt(114, VERDE, "ALTURA %+.1f M", h);
                if (d >= 10) {
                    linha_txt(138, VERDE, "DECLIVE %.1f%%", h / d * 100);
                    linha_txt(162, VERDE, "ÂNGULO %.1f°", atan2(h, d) / RAD);
                    linha_txt(186, BRANCO, "NA RAMPA %.1f M", hypot(d, h));
                } else {
                    linha_txt(138, BRANCO, "ANDE 10 M OU MAIS");
                    linha_txt(162, PRETO, ""); linha_txt(186, PRETO, "");
                }
            }
            texto(6, 232, "A ALTITUDE DO GPS ERRA ALGUNS METROS.", 1, AMARELO, PRETO);
            texto(6, 244, "USE EM TRECHOS LONGOS OU INCLINADOS.", 1, AMARELO, PRETO);
            linha_txt(268, gps_bom(g) ? VERDE : VERMELHO, !gps_bom(g) ? "SINAL FRACO" : tem_a ? "OK: NOVA PARTIDA" : "OK: MARCAR PARTIDA");
            linha_txt(296, BRANCO, "VOLTAR: SAIR");
        }
        vTaskDelay(15);
    }
}
static void tela_bussola(void) {
    int antes = -999; int64_t ult = 0;
    ret(0, 0, 240, 320, PRETO);
    for (;;) {
        int m = ler_tecla();
        if (e(m, VOLTAR) || e(m, ESQ) || e(m, OK)) return;
        if (esp_timer_get_time() - ult > 400000) {
            ult = esp_timer_get_time();
            barra();
            cabecalho("BÚSSOLA (GPS)");
            gps_t g = gps_ler();
            int vale = rumo_vale(g), r = (int)(g.rumo + 0.5) % 360;
            if (vale) linha_txt(56, VERDE, "RUMO %d° %s", r, RUMOS[(r + 22) % 360 / 45]);
            else linha_txt(56, BRANCO, g.fix ? "ANDE PARA MEDIR" : "SEM SINAL");
            linha_txt(268, BRANCO, "VELOC %.1f KM/H", g.fix ? g.vel * 3.6 : 0.0);
            int chave = vale ? r / 2 : g.rumo_em ? -1 : -2; // parado: fica o ultimo rumo, sem destaque
            if (chave != antes) { antes = chave; bussola_desenhar(r, vale, g.rumo_em != 0); }
            linha_txt(296, BRANCO, "VOLTAR: SAIR");
        }
        vTaskDelay(15);
    }
}
static void esperar_sair(void) {
    for (int m = 0; !e(m, OK) && !e(m, VOLTAR) && !e(m, ESQ); m = ler_tecla()) vTaskDelay(20);
}
static int contar_areas(int modo) { int c = 0; for (int i = 0; i < areas.n; i++) c += areas.a[i].modo == modo; return c; }
static void tela_forma(int i);
static void ver_areas(int modo) {
    int k = 0, confirma = 0, desenhar = 1;
    for (;;) {
        int total = contar_areas(modo), i = -1;
        for (int j = 0, c = 0; j < areas.n; j++) if (areas.a[j].modo == modo && c++ == k) i = j;
        if (desenhar) {
            desenhar = 0; ret(0, 0, 240, 320, PRETO); barra();
            cabecalho(modo == 2 ? "DISTÂNCIAS" : modo ? "ÁREAS POR CANTOS" : "ÁREAS ANDANDO");
            if (i < 0) linha_txt(100, BRANCO, "NADA SALVO");
            else {
                area_t a = areas.a[i];
                linha_txt(66, BRANCO, "%d DE %d", k + 1, total);
                linha_txt(92, BRANCO, "%02d/%02d/%04d %02d:%02d", a.d, a.mes, 2000 + a.ano, a.h, a.min);
                if (modo == 2) {
                    linha_txt(128, VERDE, "ANDOU %.0f M", a.per);
                    linha_txt(154, VERDE, "%.3f KM", a.per / 1000);
                } else {
                    linha_txt(128, VERDE, "%.4f HA", a.m2 / 10000);
                    linha_txt(154, VERDE, "%.3f ALQ GO", a.m2 / 48400);
                    linha_txt(180, VERDE, "%.0f M2", a.m2);
                    linha_txt(204, BRANCO, "PERÍMETRO %.0f M", a.per);
                    if (preco) linha_txt(250, VERDE, "R$ %.2f", a.m2 / 10000 * preco);
                }
                linha_txt(227, BRANCO, "PONTOS %d", a.n);
                ret(0, 272, 240, 48, PRETO);
                texto(6, 274, formas.nv[i] ? "OK: VER O DESENHO" : "SEM DESENHO GUARDADO", 1, formas.nv[i] ? VERDE : BRANCO, PRETO);
                texto(6, 286, confirma ? "DIREITA DE NOVO: APAGA A MEDIDA!" : "DIREITA 2 VEZES: APAGAR", 1, confirma ? VERMELHO : BRANCO, PRETO);
            }
            texto(6, 298, "CIMA/BAIXO: OUTRA     VOLTAR: SAIR", 1, BRANCO, PRETO);
        }
        int m = ler_tecla();
        if (e(m, VOLTAR) || e(m, ESQ)) return;
        if (m && total) {
            if (m == mapa[CIMA]) k = (k + total - 1) % total;
            if (m == mapa[BAIXO]) k = (k + 1) % total;
            if (m == mapa[OK] && i >= 0) tela_forma(i);
            if (m == mapa[DIR] && confirma) {
                forma_tirar(i);
                memmove(&areas.a[i], &areas.a[i + 1], (areas.n - i - 1) * sizeof(area_t));
                areas.n--; k = 0;
                if (!areas_salvar()) aviso("ERRO AO SALVAR", VERMELHO);
            }
            confirma = m == mapa[DIR] && !confirma;
            desenhar = 1;
        }
        vTaskDelay(15);
    }
}
static void tela_memoria(void) {
    ret(0, 0, 240, 320, PRETO); barra();
    cabecalho("USO DE MEMÓRIA");
    linha_txt(56, BRANCO, "PONTOS %d/%d", pontos.n, MAXP);
    linha_txt(78, BRANCO, "MEDIDAS %d/%d", areas.n, MAXA);
    linha_txt(100, BRANCO, "DESENHOS: %d%%", formas.n * 100 / MAXV);
    linha_txt(122, VERDE, "DADOS USADOS: %d%%", uso_dados());
    // a flash de 16 MB: o que o sistema reserva (3 copias do programa, ajustes e dados) e o que sobra
    const esp_partition_t *p = esp_ota_get_running_partition();
    esp_image_metadata_t md = {0};
    esp_partition_pos_t pos = {.offset = p ? p->address : 0, .size = p ? p->size : 0};
    int programa = p && !esp_image_get_metadata(&pos, &md) ? (int)(md.image_len / 1024) : 0;
    linha_txt(152, AMARELO, "FLASH DE 16 MB");
    if (programa) linha_txt(174, BRANCO, "PROGRAMA: %d KB", programa);
    linha_txt(196, BRANCO, "RESERVADO: 6,6 MB");
    linha_txt(218, BRANCO, "LIVRE: 9,4 MB");
    linha_txt(248, BRANCO, "RAM LIVRE %d KB", (int)(esp_get_free_heap_size() / 1024));
    linha_txt(296, BRANCO, "VOLTAR: SAIR");
    esperar_sair();
}
static void tela_ajustes(void);
static void tela_salvos(void) {
    int sel = 0;
    for (;;) {
        ret(0, 0, 240, 320, PRETO); barra();
        cabecalho("MEUS DADOS");
        for (;;) {
            char l[5][24];
            snprintf(l[0], 24, "PONTOS %d", pontos.n); // os tres seguintes sao medidas
            snprintf(l[1], 24, "ÁREAS ANDANDO %d", contar_areas(0));
            snprintf(l[2], 24, "ÁREAS P/ CANTOS %d", contar_areas(1)); // cabe ate 4 algarismos
            snprintf(l[3], 24, "DISTÂNCIAS %d", contar_areas(2));
            snprintf(l[4], 24, "USO DE MEMÓRIA");
            for (int i = 0; i < 5; i++)
                item(76 + i * 32, 28, l[i], i == sel);
            int m;
            { int t_ = 0; do { vTaskDelay(20); m = ler_tecla(); if (++t_ % 50 == 0) barra(); } while (!m); }
            if (m == mapa[CIMA]) sel = (sel + 4) % 5;
            if (m == mapa[BAIXO]) sel = (sel + 1) % 5;
            if (e(m, VOLTAR) || e(m, ESQ) || e(m, MENU)) return;
            if (m == mapa[OK]) break;
        }
        if (sel == 0) ir_ate(); else if (sel == 4) tela_memoria(); else ver_areas(sel - 1);
    }
}

static void tela_versao(void) { // "sobre o aparelho"
    int64_t ult = 0;
    static const char *antena[] = {"SEM INFORMAÇÃO", "OK", "DESLIGADA", "EM CURTO"};
    ret(0, 0, 240, 320, PRETO); barra();
    texto(6, 26, "SOBRE O APARELHO", 1, AMARELO, PRETO);
    for (;;) {
        int m = ler_tecla();
        if (e(m, OK) || e(m, VOLTAR)) return;
        int64_t agora = esp_timer_get_time();
        if (agora - ult > 1000000) {
            ult = agora;
            int uso[2]; uso_cpu(uso);
            barra();
            gps_t g = gps_ler();
            char l[22][48]; int n = 0;
            #define L(...) snprintf(l[n++], 48, __VA_ARGS__)
            L("CUSTOM FIRMWARE LANDMETER ZL190 PLUS"); L("PLACA NB-88_MB V2.2");
            L("VERSÃO " VERSAO "  " __DATE__);
            L("ESP32-S3  2 NÚCLEOS 240 MHZ");
            L("USO DO PROCESSADOR: %d%% E %d%%", uso[0], uso[1]);
            L("RAM DO CHIP: 512 KB");
            int livre = esp_get_free_heap_size() / 1024, minimo = esp_get_minimum_free_heap_size() / 1024;
            L("PARA O PROGRAMA: %d KB", ram_total());
            L("EM USO: %d KB  LIVRE: %d KB", ram_total() - livre, livre);
            L("PICO DE USO: %d KB", ram_total() - minimo);
            L("FLASH: 16 MB");
            L("TEMPERATURA DO CHIP: %d°C", temperatura());
            L("TELA: 240 X 320  ST7789");
            L("GPS: TD1050  115200");
            L("%.23s", g.ident[0] ? g.ident : "MODELO NÃO ANUNCIADO");
            L("ANTENA: %s", antena[g.antena & 3]);
            L("SATÉLITES: %d À VISTA  %d EM USO", g.vistos, g.sats);
            L("GPS (EUA): %d  BEIDOU (CHINA): %d", g.v[0], g.v[1]);
            L("GLONASS (RÚSSIA): %d  GALILEO: %d", g.v[2], g.v[3]);
            L("BATERIA: %d%% (ESTIMADA)", bateria_pct()); L("LIPO 3,7 V  4000 MAH  14,8 WH");
            #undef L
            for (int i = 0; i < n; i++) {
                for (char *c = l[i]; *c; c++) if (*c >= 'a' && *c <= 'z') *c -= 32;
                ret(0, 38 + i * 10, 240, 10, PRETO);
                texto(6, 38 + i * 10, l[i], 1, BRANCO, PRETO);
            }
            texto(6, 246, "EDITADO POR", 1, BRANCO, PRETO);
            texto(6, 260, "ATHOS BORGES", 3, AMARELO, PRETO);
            texto(6, 304, "OK OU VOLTAR: SAIR", 1, BRANCO, PRETO);
        }
        vTaskDelay(15);
    }
}

// LED no GPIO 46 (o firmware original o chama de "uvLed"); apaga ao sair da tela
// lanterna: 0 = LED branco (GPIO 45), 1 = LED ultravioleta (GPIO 46); os dois acendem em nivel alto
static void luz(int qual, int pct) {
    static int pronto[2];
    ledc_channel_t canal = qual ? LEDC_CHANNEL_1 : LEDC_CHANNEL_3;
    if (!pronto[qual]) {
        if (!pct) return; // nunca foi ligado: nao mexe no pino
        ledc_timer_config_t tm = {.speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = 10, .timer_num = LEDC_TIMER_1, .freq_hz = 1000};
        ledc_channel_config_t ch = {.gpio_num = qual ? 46 : 45, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = canal, .timer_sel = LEDC_TIMER_1};
        if (ledc_timer_config(&tm) || ledc_channel_config(&ch)) return;
        pronto[qual] = 1;
    }
    ledc_set_duty(LEDC_LOW_SPEED_MODE, canal, pct * 1023 / 100);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, canal);
}
static void led46(int pct) { luz(1, pct); }
static void led45(int pct) { luz(0, pct); }
static virt_t v_diag, v_lista, v_soma;
static char diag[4096], registros[1600];
static void gerar_arquivos(void);
static int so_diagnostico; // a tela do Wi-Fi aberta so para entregar o diagnostico
static void tela_atualizar(void) {
    char senha[20] = "";
    medicao_guardar(); // guarda medicao pendente e libera a memoria da caminhada para o Wi-Fi
    free(v); v = NULL; med_n = 0;
    ret(0, 0, 240, 320, PRETO); barra();
    cabecalho(so_diagnostico ? "DIAGNÓSTICO" : "WI-FI");
    linha_txt(150, BRANCO, "LIGANDO O WI-FI...");
    gerar_arquivos();
    const char *falhou = atualiza_iniciar(senha, VERSAO, (virt_t *const[]){&v_pontos, &v_areas, &v_kml, &v_diag});
    ret(0, 50, 240, 270, PRETO);
    if (falhou) { linha_txt(150, VERMELHO, "FALHOU:"); linha_txt(174, VERMELHO, "%s", falhou); }
    else {
        linha_txt(52, AMARELO, "VERSÃO %s", VERSAO);
        linha_txt(76, BRANCO, "1. ENTRE NA REDE");
        linha_txt(96, VERDE, "LandMeter-GPS");
        linha_txt(120, BRANCO, "SENHA");
        linha_txt(140, VERDE, "%s", senha);
        linha_txt(164, BRANCO, "2. NO NAVEGADOR");
        linha_txt(184, VERDE, "192.168.4.1");
        if (so_diagnostico) texto(6, 274, "NA PÁGINA: 'BAIXAR DIAGNÓSTICO'", 1, AMARELO, PRETO);
    }
    int baixou = 0;
    linha_txt(296, BRANCO, "VOLTAR: MENU");
    int antes = -2, ligado = -1; const char *erro_antes = NULL;
    for (int volta = 1;; volta++) {
        vTaskDelay(100);
        if (volta % 10 == 0) barra();
        int c = !falhou && atualiza_conectado();
        if (!falhou && c != ligado) {
            ligado = c;
            if (c) som_ok();
            ret(0, 208, 240, 22, c ? VERDE : PRETO);
            if (c) texto(12, 209, "APARELHO CONECTADO", 2, PRETO, pintar(VERDE));
            else linha_txt(209, BRANCO, "AGUARDANDO...");
        }
        if (so_diagnostico && !baixou && atualiza_diag_baixado()) {
            baixou = 1; som_ok();
            ret(0, 208, 240, 22, VERDE);
            texto(36, 209, "ARQUIVO BAIXADO", 2, PRETO, pintar(VERDE));
        }
        int p = atualiza_progresso(), m = ler_tecla();
        const char *erro = atualiza_erro();
        if (p != antes || erro != erro_antes) {
            antes = p; erro_antes = erro;
            ret(0, 232, 240, 38, PRETO);
            if (p >= 0) linha_txt(232, AMARELO, "RECEBENDO %d%%", p);
            else if (erro) {
                char l[39];
                snprintf(l, sizeof l, "%.38s", erro); texto(6, 236, l, 1, VERMELHO, PRETO);
                if (strlen(erro) > 38) { snprintf(l, sizeof l, "%.38s", erro + 38); texto(6, 250, l, 1, VERMELHO, PRETO); }
            }
        }
        if (p == 100) { linha_txt(250, VERDE, "CONFERIDO! REINICIA"); vTaskDelay(3000); esp_restart(); }
        if (p >= 0) continue; // nao sai no meio do envio
        if (m && e(m, VOLTAR)) break;
    }
    atualiza_parar();
}
static void tela_luz(void) {
    static const int niveis[] = {10, 30, 60, 100};
    int ligado = 0, nivel = luz_nivel, qual = luz_qual; // como ficou da ultima vez
    ret(0, 0, 240, 320, PRETO);
    for (;;) {
        barra();
        cabecalho("LANTERNA");
        linha_txt(70, VERDE, qual ? "LUZ ULTRAVIOLETA" : "LUZ BRANCA");
        linha_txt(104, ligado ? AMARELO : BRANCO, ligado ? "LIGADA" : "DESLIGADA");
        linha_txt(134, BRANCO, "FORÇA %d%%", niveis[nivel]);
        linha_txt(180, VERMELHO, qual ? "NÃO OLHE PARA ELA" : "NÃO OLHE DE PERTO");
        linha_txt(224, BRANCO, "OK: LIGA/DESLIGA");
        linha_txt(248, BRANCO, "CIMA/BAIXO: FORÇA");
        linha_txt(272, BRANCO, "ESQ/DIR: TROCA LUZ");
        linha_txt(296, BRANCO, "VOLTAR: SAIR");
        int m;
        { int t_ = 0; do { vTaskDelay(20); m = ler_tecla(); if (++t_ % 50 == 0) barra(); } while (!m); }
        if (e(m, VOLTAR)) {
            luz(0, 0); luz(1, 0);
            if (nivel != luz_nivel) { luz_nivel = nivel; ajuste_salvar("luznivel", nivel); } // grava so ao sair e so se mudou
            if (qual != luz_qual) { luz_qual = qual; ajuste_salvar("luzqual", qual); }
            return;
        }
        if (e(m, DIR) || e(m, ESQ)) { luz(qual, 0); qual = !qual; }
        if (m == mapa[OK]) ligado = !ligado;
        if (m == mapa[CIMA] && nivel < 3) nivel++;
        if (m == mapa[BAIXO] && nivel > 0) nivel--;
        luz(qual, ligado ? niveis[nivel] : 0);
    }
}
static void ajuste_salvar(const char *nome, int v) {
    nvs_handle_t h;
    if (!nvs_open("nb88", NVS_READWRITE, &h)) { nvs_set_i32(h, nome, v); nvs_commit(h); nvs_close(h); }
}
// tira da memoria so o que esta estragado; o que esta certo nao muda
static int posicao_ok(pos_t p) { return isfinite(p.lat) && isfinite(p.lon) && fabs(p.lat) <= 90 && fabs(p.lon) <= 180; }
static void verificar_memoria(void) {
    int np = 0, na = 0, fora = 0, ok = 1;
    int comeco = 0;
    for (int i = 0; i < pontos.n; i++) {
        comeco |= pontos.figura[i];
        if (!posicao_ok(pontos.p[i])) { fora++; continue; }
        pontos.p[np] = pontos.p[i]; pontos.nome[np] = pontos.nome[i]; pontos.figura[np] = comeco;
        comeco = 0;
        np++;
    }
    na = areas.n;
    for (int i = areas.n - 1; i >= 0; i--) {
        area_t a = areas.a[i];
        if (isfinite(a.m2) && isfinite(a.per) && a.m2 >= 0 && a.per >= 0 && a.n >= (a.modo == 2 ? 2 : 3)) continue;
        forma_tirar(i);
        memmove(&areas.a[i], &areas.a[i + 1], (areas.n - i - 1) * sizeof(area_t));
        areas.n--; fora++;
    }
    if (np != pontos.n) { pontos.n = np; ok &= pontos_salvar(); }
    if (na != areas.n) ok &= areas_salvar();
    ret(0, 0, 240, 320, PRETO); barra();
    cabecalho("VERIFICAR MEMÓRIA");
    linha_txt(100, BRANCO, "PONTOS CERTOS: %d", pontos.n);
    linha_txt(126, BRANCO, "ÁREAS CERTAS: %d", areas.n);
    if (!ok) linha_txt(180, VERMELHO, "ERRO AO SALVAR");
    else if (fora) linha_txt(180, AMARELO, "REMOVIDOS: %d", fora);
    else linha_txt(180, VERDE, "NENHUM DEFEITO");
    linha_txt(296, BRANCO, "TECLA: VOLTAR");
    while (!ler_tecla()) vTaskDelay(20);
}
// troca a senha do Wi-Fi no proprio aparelho: 8 a 19 letras maiusculas ou numeros
static void tela_senha(void) {
    static const char letras[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    const int q = sizeof letras - 1;
    char s[20] = "", atual[20] = ""; size_t tam = sizeof atual;
    nvs_handle_t h;
    if (!nvs_open("nb88", NVS_READONLY, &h)) { if (nvs_get_str(h, "senhatxt", atual, &tam)) atual[0] = 0; nvs_close(h); }
    memset(s, ' ', 19); memcpy(s, atual, strnlen(atual, 19));
    int pos = 0;
    ret(0, 0, 240, 320, PRETO); barra();
    cabecalho("SENHA DO WI-FI");
    linha_txt(70, BRANCO, "8 A 19 LETRAS");
    linha_txt(90, BRANCO, "OU NÚMEROS");
    linha_txt(190, BRANCO, "CIMA/BAIXO: LETRA");
    linha_txt(214, BRANCO, "ESQ/DIR: POSIÇÃO");
    linha_txt(250, VERDE, "OK: SALVAR");
    linha_txt(296, BRANCO, "VOLTAR: CANCELAR");
    for (;;) {
        for (int i = 0; i < 19; i++) {
            char c[2] = {s[i], 0};
            texto(6 + i * 12, 130, c, 2,  i == pos ? sobre() : BRANCO, i == pos ? pintar(VERDE) : PRETO);
        }
        int m;
        { int t_ = 0; do { vTaskDelay(20); m = ler_tecla(); if (++t_ % 50 == 0) barra(); } while (!m); }
        if (e(m, VOLTAR)) return;
        const char *p = memchr(letras, s[pos], q);
        int l = p ? p - letras : 0;
        if (m == mapa[CIMA]) s[pos] = letras[(l + 1) % q];
        if (m == mapa[BAIXO]) s[pos] = letras[(l + q - 1) % q];
        if (m == mapa[DIR]) pos = (pos + 1) % 19;
        if (m == mapa[ESQ]) pos = (pos + 18) % 19;
        if (m == mapa[OK]) {
            int n = 19;
            while (n && s[n - 1] == ' ') n--;
            if (n < 8) { aviso("MÍNIMO 8", VERMELHO); }
            else if (memchr(s, ' ', n)) { aviso("SEM ESPAÇOS", VERMELHO); }
            else {
                char nova[20]; memcpy(nova, s, n); nova[n] = 0;
                int ok = 0;
                if (!nvs_open("nb88", NVS_READWRITE, &h)) { ok = !nvs_set_str(h, "senhatxt", nova) && !nvs_commit(h); nvs_close(h); }
                aviso(ok ? "SENHA SALVA" : "ERRO AO SALVAR", ok ? VERDE : VERMELHO);
                return;
            }
            // o aviso pode ter coberto a tela: redesenha as instrucoes
            ret(0, 0, 240, 320, PRETO); barra();
            cabecalho("SENHA DO WI-FI");
            linha_txt(70, BRANCO, "8 A 19 LETRAS");
            linha_txt(90, BRANCO, "OU NÚMEROS");
            linha_txt(190, BRANCO, "CIMA/BAIXO: LETRA");
            linha_txt(214, BRANCO, "ESQ/DIR: POSIÇÃO");
            linha_txt(250, VERDE, "OK: SALVAR");
            linha_txt(296, BRANCO, "VOLTAR: CANCELAR");
        }
    }
}
// com a bateria cheia e fora do cabo, o valor lido passa a valer 4,18 V
static void tela_calibrar(void) {
    ret(0, 0, 240, 320, PRETO); barra();
    cabecalho("CALIBRAR BATERIA");
    linha_txt(80, BRANCO, "1. CARREGUE ATÉ");
    linha_txt(104, BRANCO, "   ENCHER");
    linha_txt(128, BRANCO, "2. TIRE DO CABO");
    linha_txt(250, VERDE, "OK: ESTÁ CHEIA");
    linha_txt(296, BRANCO, "VOLTAR: CANCELAR");
    int m;
    do { vTaskDelay(20); m = ler_tecla(); } while (!e(m, OK) && !e(m, VOLTAR));
    if (e(m, VOLTAR)) return;
    if (cabo()) { aviso("TIRE DO CABO", VERMELHO); return; }
    int pino = bateria_mv(), f = pino > 0 ? 4180 * 1000 / pino : 0;
    if (f < 1200 || f > 3000) { aviso("LEITURA ESTRANHA", VERMELHO); return; }
    bat_fator = f; ajuste_salvar("batfator", f);
    aviso("CALIBRADA", VERDE);
}
// numero de ate 6 algarismos; devolve o novo valor, ou o que estava se cancelar
static int tela_numero(const char *titulo, const char *nota, int valor) {
    char d[8];
    snprintf(d, sizeof d, "%06d", valor < 0 ? 0 : valor > 999999 ? 999999 : valor);
    int pos = 5;
    ret(0, 0, 240, 320, PRETO); barra();
    cabecalho("%s", titulo);
    linha_txt(70, BRANCO, "%s", nota);
    linha_txt(190, BRANCO, "CIMA/BAIXO: NÚMERO");
    linha_txt(214, BRANCO, "ESQ/DIR: POSIÇÃO");
    linha_txt(250, VERDE, "OK: SALVAR");
    linha_txt(296, BRANCO, "VOLTAR: CANCELAR");
    for (;;) {
        for (int i = 0; i < 6; i++) {
            char c[2] = {d[i], 0};
            texto(66 + i * 18, 120, c, 3,  i == pos ? sobre() : BRANCO, i == pos ? pintar(VERDE) : PRETO);
        }
        int m;
        { int t_ = 0; do { vTaskDelay(20); m = ler_tecla(); if (++t_ % 50 == 0) barra(); } while (!m); }
        if (e(m, VOLTAR)) return valor;
        if (m == mapa[CIMA]) d[pos] = d[pos] == '9' ? '0' : d[pos] + 1;
        if (m == mapa[BAIXO]) d[pos] = d[pos] == '0' ? '9' : d[pos] - 1;
        if (m == mapa[DIR]) pos = (pos + 1) % 6;
        if (m == mapa[ESQ]) pos = (pos + 5) % 6;
        if (m == mapa[OK]) return atoi(d);
    }
}
// menu em lista; devolve a posicao escolhida, ou -1 (voltar), -2 (folha), -3 (alfinete), -4 (engrenagem)
static int menu_escolher(const char *titulo, const char *const *nomes_item, int n, int *sel) {
    int letras = 0;
    for (const char *c = titulo; *c; c++) letras += (*c & 0xC0) != 0x80;
    ret(0, 0, 240, 320, PRETO);
    texto(120 - letras * 9, 27, titulo, 3, VERDE, PRETO);
    ret(0, 59, 240, 2, VERDE);
    barra();
    ret(0, 288, 240, 1, VERDE);
    texto(6, 298, "OK: ABRIR    VOLTAR: SAIR", 1, BRANCO, PRETO);
    for (;;) {
        for (int i = 0; i < n; i++)
            item(72 + i * 30, 28, nomes_item[i], i == *sel);
        int m, t = 0;
        do { vTaskDelay(20); m = ler_tecla(); if (++t % 50 == 0) barra(); } while (!m); // a barra se renova
        if (m == mapa[CIMA]) *sel = (*sel + n - 1) % n;
        if (m == mapa[BAIXO]) *sel = (*sel + 1) % n;
        if (m == mapa[OK]) return *sel;
        if (e(m, VOLTAR) || e(m, ESQ)) return -1;
        if (e(m, MENU)) return -2;
        if (e(m, MARCAR)) return -3;
        if (e(m, AJUSTE)) return -4;
    }
}
static void ajustes_grupo(const char *titulo, const int *ids, int n) {
    static const char *fmt[] = {"GRAUS", "GRAU MIN", "GRAU MIN SEG"};
    int pos = 0;
    ret(0, 0, 240, 320, PRETO);
    for (;;) {
        barra();
        cabecalho("%s", titulo);
        static const char *bat[] = {"PORCENTO", "MILIVOLT", "OCULTA"};
        static const char *cor[2][4] = {{"VERDE", "AZUL CLARO", "LARANJA", "ROSA"}, {"VERDE", "AZUL", "LARANJA", "ROXO"}};
        char l[18][24];
        if (preco) snprintf(l[17], 24, "PREÇO/HA: R$ %d", preco);
        else snprintf(l[17], 24, "PREÇO/HA: NÃO");
        snprintf(l[16], 24, lcd_modo ? "APAGA: TELA TODA" : "APAGA: SÓ A LUZ");
        snprintf(l[15], 24, "CALIBRAR BATERIA");
        if (TERMICAS[termica]) snprintf(l[14], 24, "PROT. CALOR: %d°C", TERMICAS[termica]);
        else snprintf(l[14], 24, "PROT. CALOR: NÃO");
        snprintf(l[13], 24, "SENHA DO WI-FI");
        if (TEMPOS[apaga]) snprintf(l[12], 24, "APAGA TELA: %d MIN", TEMPOS[apaga]);
        else snprintf(l[12], 24, "APAGA TELA: NUNCA");
        snprintf(l[10], 24, "SOM: %s", som ? "LIGADO" : "DESLIGADO");
        snprintf(l[11], 24, "TESTAR SOM");
        snprintf(l[9], 24, "VERIFICAR MEMÓRIA");
        snprintf(l[8], 24, "GRAVAR A CADA %d M", passo_m);
        snprintf(l[5], 24, "TEMA: %s", tema ? "CLARO" : "ESCURO");
        snprintf(l[6], 24, "COR: %s", cor[tema][destaque]);
        snprintf(l[7], 24, "SOBRE O APARELHO");
        snprintf(l[4], 24, "BATERIA: %s", bat[bat_modo]);
        snprintf(l[0], 24, "BRILHO: %d", brilho);
        snprintf(l[1], 24, "COORD: %s", fmt[formato]);
        snprintf(l[2], 24, "FUSO: UTC%d", fuso);
        snprintf(l[3], 24, "REFAZER TECLAS");
        for (int i = 0; i < n; i++) {
            item(70 + i * 30, 28, l[ids[i]], i == pos);
        }
        linha_txt(270, BRANCO, "OK/ESQ/DIR: MUDAR");
        linha_txt(296, BRANCO, "VOLTAR: SAIR");
        int m;
        { int t_ = 0; do { vTaskDelay(20); m = ler_tecla(); if (++t_ % 50 == 0) barra(); } while (!m); }
        if (e(m, VOLTAR) || e(m, AJUSTE)) return;
        if (m == mapa[CIMA]) pos = (pos + n - 1) % n;
        if (m == mapa[BAIXO]) pos = (pos + 1) % n;
        int sel = ids[pos];
        int d = e(m, DIR) || e(m, OK) ? 1 : e(m, ESQ) ? -1 : 0;
        if (!d) continue;
        if (sel == 0) brilho_mudar(brilho + d);
        else if (sel == 1) { formato = (formato + d + 3) % 3; ajuste_salvar("formato", formato); }
        else if (sel == 2) { fuso += d; fuso = fuso > -2 ? -5 : fuso < -5 ? -2 : fuso; ajuste_salvar("fuso", fuso); }
        else if (sel == 5 || sel == 6) {
            if (sel == 5) { tema = !tema; ajuste_salvar("tema", tema); }
            else { destaque = (destaque + d + 4) % 4; ajuste_salvar("cor", destaque); }
            ret(0, 0, 240, 320, PRETO);
        }
        else if (sel == 17) {
            if (e(m, OK)) { preco = tela_numero("PREÇO POR HECTARE", "0 = NÃO MOSTRAR", preco); ajuste_salvar("preco", preco); ret(0, 0, 240, 320, PRETO); }
        }
        else if (sel == 16) { lcd_modo = !lcd_modo; ajuste_salvar("lcdoff", lcd_modo); }
        else if (sel == 15) { if (e(m, OK)) { tela_calibrar(); ret(0, 0, 240, 320, PRETO); } }
        else if (sel == 14) { termica = (termica + d + 6) % 6; ajuste_salvar("termica", termica); }
        else if (sel == 13) { if (e(m, OK)) { tela_senha(); ret(0, 0, 240, 320, PRETO); } }
        else if (sel == 12) { apaga = (apaga + d + 6) % 6; ajuste_salvar("apaga", apaga); }
        else if (sel == 10) { som = !som; ajuste_salvar("som", som); som_ok(); }
        else if (sel == 11) { if (e(m, OK)) { static const int n[] = {523, 659, 784, 1047}; bip(n, 4, 300); } }
        else if (sel == 8) { passo_m = (passo_m - 1 + d + 200) % 200 + 1; ajuste_salvar("passo", passo_m); }
        else if (sel == 4) { bat_modo = (bat_modo + d + 3) % 3; ajuste_salvar("bateria", bat_modo); }
        else if (sel == 3 && e(m, OK)) {
            ret(0, 0, 240, 320, PRETO); barra();
            linha_txt(60, AMARELO, "REFAZER TECLAS?");
            linha_txt(120, BRANCO, "SERÁ PRECISO");
            linha_txt(144, BRANCO, "APERTAR TODAS");
            linha_txt(230, AMARELO, "DIREITA: SIM");
            linha_txt(260, BRANCO, "VOLTAR: NÃO");
            int r;
            do { vTaskDelay(20); r = ler_tecla(); } while (!e(r, DIR) && !e(r, VOLTAR));
            if (e(r, VOLTAR)) { ret(0, 0, 240, 320, PRETO); continue; }
            memset(mapa, 0, sizeof mapa); aprender(); mapa[LIGA] = 1 << 13; teclas_salvar();
            ret(0, 0, 240, 320, PRETO);
        }
    }
}
static void tela_ajustes(void) {
    static const char *grupo[] = {"TELA", "GPS E MEDIDAS", "SOM", "ENERGIA", "SISTEMA"};
    static const int tela[] = {0, 5, 6, 12, 16}, gps_med[] = {1, 2, 8, 17}, audio[] = {10, 11}, energia[] = {4, 15, 14}, sistema[] = {3, 13};
    static const int *const ids[] = {tela, gps_med, audio, energia, sistema};
    static const int quantos[] = {5, 4, 2, 3, 2};
    int sel = 0;
    for (;;) {
        int g = menu_escolher("AJUSTES", grupo, 5, &sel);
        if (g < 0) return;
        ajustes_grupo(grupo[g], ids[g], quantos[g]);
    }
}

static int usb_antes = -1, usb_pct = -1; // o que ja esta desenhado
static int usb_sair(int conectado) {
    if (quente()) return 1; // sai do modo USB, e a proxima leitura de tecla desliga
    if (conectado != usb_antes) {
        usb_antes = conectado;
        linha_txt(120, conectado ? VERDE : AMARELO, conectado ? "CONECTADO" : "LIGUE O CABO USB");
    }
    static int64_t ub;
    if (esp_timer_get_time() - ub > 1000000) { ub = esp_timer_get_time(); barra(); }
    int pct = atualiza_progresso();
    if (pct != usb_pct) { usb_pct = pct; if (pct >= 0) linha_txt(190, AMARELO, "ATUALIZANDO %d%%", pct); }
    int m = ler_tecla();
    return e(m, VOLTAR);
}
// acrescenta sem nunca passar do fim do buffer
static void anexa(char *b, size_t max, const char *fmt, ...) {
    size_t n = strlen(b);
    va_list a; va_start(a, fmt); vsnprintf(b + n, max - n, fmt, a); va_end(a);
}
// arquivos com os dados salvos, usados no modo USB e na pagina do Wi-Fi
static int net_linha; static int64_t net_baixando;
static void net_registrar(uint16_t cor, const char *fmt, ...) { // uma linha no historico da tela
    char s[39]; va_list a; va_start(a, fmt); vsnprintf(s, sizeof s, fmt, a); va_end(a);
    if (net_linha > 6) net_linha = 6; // cheio: a ultima linha e reaproveitada
    ret(0, 142 + 12 * net_linha, 240, 10, PRETO);
    texto(6, 142 + 12 * net_linha++, s, 1, cor, PRETO);
}
static char net_antes[64]; static const char *net_fase; static int net_pct, net_quedas;
static void net_rede(void) {
    const internet_t *i = internet_info();
    char s[64];
    snprintf(s, sizeof s, "%s|%s|%d", i->rede, i->ip, i->sinal);
    if (!i->rede[0] || !strcmp(s, net_antes)) return;
    strcpy(net_antes, s);
    ret(0, 62, 240, 74, PRETO);
    texto(6, 64, "REDE", 1, AMARELO, PRETO);
    if (strlen(i->rede) <= 19) texto(6, 78, i->rede, 2, VERDE, PRETO);
    else texto(6, 82, i->rede, 1, VERDE, PRETO);
    char l[39];
    snprintf(l, sizeof l, "IP: %s", i->ip[0] ? i->ip : "---"); texto(6, 106, l, 1, BRANCO, PRETO);
    if (i->sinal) {
        snprintf(l, sizeof l, "SINAL: %d DBM (%s)", i->sinal, i->sinal > -60 ? "ÓTIMO" : i->sinal > -75 ? "BOM" : "FRACO");
        texto(6, 120, l, 1, i->sinal > -75 ? BRANCO : AMARELO, PRETO);
    }
}
static int internet_passo(const char *fase, int pct) {
    const internet_t *i = internet_info();
    net_rede();
    if (i->quedas != net_quedas) { net_quedas = i->quedas; if (net_quedas <= 2) net_registrar(AMARELO, "TENTATIVA %d FALHOU (CÓDIGO %d)", net_quedas, i->motivo); }
    if (fase != net_fase) {
        net_fase = fase;
        if (!strcmp(fase, "BAIXANDO")) { net_registrar(VERDE, "VERSÃO NOVA: %s", i->nova); net_baixando = esp_timer_get_time(); }
        net_registrar(BRANCO, "%s", fase);
    }
    if (pct >= 0 && pct != net_pct) {
        net_pct = pct;
        linha_txt(232, AMARELO, "%d%%", pct);
        ret(10, 258, 220, 10, BRANCO); ret(11 + pct * 218 / 100, 259, 218 - pct * 218 / 100, 8, PRETO);
        int64_t t = esp_timer_get_time() - net_baixando;
        char l[39];
        snprintf(l, sizeof l, "%d DE %d KB   %d KB/S   ", i->lido_kb, i->total_kb, t > 500000 ? (int)(i->lido_kb * 1000000LL / t) : 0);
        texto(6, 274, l, 1, BRANCO, PRETO);
    }
    static int64_t ub;
    if (esp_timer_get_time() - ub > 1000000) { ub = esp_timer_get_time(); barra(); }
    ler_tecla(); // mantem a protecao de temperatura durante o download
    return teclas() == mapa[VOLTAR];
}
static void tela_internet(void) {
    medicao_guardar();
    free(v); v = NULL; med_n = 0;
    ret(0, 0, 240, 320, PRETO); barra();
    texto(6, 26, "INTERNET", 1, AMARELO, PRETO);
    linha_txt(36, BRANCO, "VERSÃO %s", VERSAO);
    linha_txt(296, BRANCO, "VOLTAR: CANCELA");
    net_linha = 0; net_antes[0] = 0; net_fase = NULL; net_pct = -1; net_quedas = 0;
    net_registrar(BRANCO, "LIGANDO O WI-FI");
    const char *falhou = internet_atualizar(VERSAO, internet_passo);
    const internet_t *i = internet_info();
    nvs_handle_t nh; // guarda o resultado para o diagnostico
    if (!nvs_open("nb88", NVS_READWRITE, &nh)) {
        char r[96];
        snprintf(r, sizeof r, "%s (versao %s, sinal %d, motivo %d)", falhou ? falhou : "instalada", VERSAO, i->sinal, i->motivo);
        nvs_set_str(nh, "ultnet", r); nvs_commit(nh); nvs_close(nh);
    }
    if (!falhou) {
        net_registrar(VERDE, "ASSINATURA E SHA-256 CONFERIDOS");
        linha_txt(232, VERDE, "REINICIANDO...");
        vTaskDelay(3000); esp_restart();
    }
    if (i->nova[0] && strstr(falhou, "ATUALIZADO")) net_registrar(VERDE, "NO GITHUB: %s  AQUI: %s", i->nova, VERSAO);
    ultima_tecla = esp_timer_get_time(); // o resultado tem que aparecer
    if (apagada) { apagada = 0; brilho_aplicar(); }
    ret(0, 228, 240, 68, PRETO);
    linha_txt(232, strstr(falhou, "ATUALIZADO") ? VERDE : VERMELHO, "%s", falhou);
    if (i->motivo && !i->ip[0]) { char l[39]; snprintf(l, sizeof l, "CÓDIGO DO WI-FI: %d", i->motivo); texto(6, 258, l, 1, BRANCO, PRETO); }
    if (strstr(falhou, "CADASTRADA")) {
        texto(6, 258, "ABRA O WI-FI, ENTRE EM 192.168.4.1", 1, BRANCO, PRETO);
        texto(6, 272, "E SALVE A SUA REDE", 1, BRANCO, PRETO);
    }
    linha_txt(296, BRANCO, "VOLTAR: MENU");
    while (teclas()) vTaskDelay(20);
    int m;
    if (strcmp(falhou, "CANCELADO")) do { vTaskDelay(20); m = ler_tecla(); } while (!e(m, VOLTAR));
    atualiza_parar();
}
/* ---------- diagnostico para enviar a quem mantem o firmware (sem coordenadas nem senhas) ---------- */
static void registros_ler(void) {
    nvs_handle_t h; size_t tam = sizeof registros;
    registros[0] = 0;
    if (nvs_open("nb88", NVS_READONLY, &h)) return;
    if (nvs_get_str(h, "registros", registros, &tam)) registros[0] = 0;
    nvs_close(h);
}
// uma linha com o estado deste momento
static void estado_agora(char *s, size_t max) {
    gps_t g = gps_ler();
    snprintf(s, max, "%02d/%02d/%02d %02d:%02d UTC %llds bat=%dmV p0=%02X g=%d%d%d%d teclas=%04X temp=%d sats=%d/%d sinal=%d fix=%d heap=%u\r\n",
             g.d, g.mes, g.ano, g.h, g.min, esp_timer_get_time() / 1000000, bateria_volts(), aw_r(0x00),
             gpio_get_level(0), gpio_get_level(11), gpio_get_level(12), gpio_get_level(16), teclas(), temperatura(),
             g.sats, g.vistos, g.sinal, g.fix, (unsigned)esp_get_free_heap_size());
}
static int registro_salvar(void) { // guarda os mais novos; descarta linhas antigas quando enche
    char s[200];
    registros_ler(); estado_agora(s, sizeof s);
    while (strlen(registros) + strlen(s) >= sizeof registros) {
        char *fim = strchr(registros, '\n');
        if (!fim) { registros[0] = 0; break; }
        memmove(registros, fim + 1, strlen(fim + 1) + 1);
    }
    strcat(registros, s);
    nvs_handle_t h;
    if (nvs_open("nb88", NVS_READWRITE, &h)) return 0;
    int ok = !nvs_set_str(h, "registros", registros) && !nvs_commit(h);
    nvs_close(h);
    return ok;
}
// conta as partidas e lembra a ultima que foi causada por falha
static void partida_contar(void) {
    int r = esp_reset_reason();
    int falha = r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT || r == ESP_RST_BROWNOUT;
    nvs_handle_t h; uint32_t n = 0;
    if (nvs_open("nb88", NVS_READWRITE, &h)) return;
    nvs_get_u32(h, "partidas", &n); nvs_set_u32(h, "partidas", n + 1);
    if (falha) { n = 0; nvs_get_u32(h, "falhas", &n); nvs_set_u32(h, "falhas", n + 1); nvs_set_u32(h, "ultfalha", r); }
    nvs_commit(h); nvs_close(h);
}
// chip, versoes guardadas, memoria e ajustes; nada de posicao, nome de rede ou senha
static void diag_sistema(void) {
    esp_chip_info_t c; esp_chip_info(&c);
    uint32_t flash = 0; esp_flash_get_size(NULL, &flash);
    const esp_app_desc_t *a = esp_app_get_description();
    anexa(diag, sizeof diag, "chip: rev=%d nucleos=%d flash=%uMB idf=%s compilado=%s %s\r\n",
          c.revision, c.cores, (unsigned)(flash >> 20), a->idf_ver, a->date, a->time);
    static const char *const part[] = {"factory", "ota_0", "ota_1"};
    static const char *const estado[] = {"nova", "aguardando_confirmacao", "confirmada", "invalida", "cancelada"};
    for (int i = 0; i < 3; i++) {
        const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, part[i]);
        esp_app_desc_t d; esp_ota_img_states_t e = ESP_OTA_IMG_UNDEFINED;
        if (!p || esp_ota_get_partition_description(p, &d)) { anexa(diag, sizeof diag, "particao %s: vazia\r\n", part[i]); continue; }
        esp_ota_get_state_partition(p, &e);
        anexa(diag, sizeof diag, "particao %s: versao=%.15s estado=%s\r\n", part[i], d.version, (unsigned)e < 5 ? estado[e] : "-");
    }
    anexa(diag, sizeof diag, "memoria: total=%u maior_bloco=%u\r\n",
          (unsigned)heap_caps_get_total_size(MALLOC_CAP_8BIT), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    nvs_stats_t n;
    if (!nvs_get_stats(NULL, &n)) anexa(diag, sizeof diag, "memoria_de_dados: usadas=%u livres=%u total=%u\r\n",
          (unsigned)n.used_entries, (unsigned)n.free_entries, (unsigned)n.total_entries);
    anexa(diag, sizeof diag, "dados: pontos=%d/%d areas=%d/%d area_propria=%s\r\n", pontos.n, MAXP, areas.n, MAXA, part_dados ? "sim" : "NAO");
    anexa(diag, sizeof diag, "bateria: %dmV %d%% fator=%d cabo=%d carregando=%d salto_do_carregador=%dmV\r\n",
          bateria_volts(), bateria_pct(), bat_fator, cabo(), carregando(), bat_delta);
    anexa(diag, sizeof diag, "temperatura: agora=%d maxima=%d\r\n", temperatura(), temp_max);
    gps_t g = gps_ler();
    anexa(diag, sizeof diag, "precisao: hdop=%.1f fix=%d rumo=%.0f vel=%.1fm/s rumo_valido=%d\r\n", g.hdop, g.fix, g.rumo, g.vel, rumo_vale(g));
    anexa(diag, sizeof diag, "tela_e_som: tema=%d cor=%d lcd_desliga=%d som=%d\r\n", tema, destaque, lcd_modo, som);
    anexa(diag, sizeof diag, "medidas: fuso=%d formato=%d passo=%dm preco=%d\r\n", fuso, formato, passo_m, preco != 0);
    nvs_handle_t h; char rede = 0, ult[96] = "nunca usada"; size_t t = sizeof ult, tr = 0;
    if (!nvs_open("nb88", NVS_READONLY, &h)) {
        rede = !nvs_get_str(h, "redessid", NULL, &tr) && tr > 1;
        nvs_get_str(h, "ultnet", ult, &t);
        nvs_close(h);
    }
    anexa(diag, sizeof diag, "internet: rede_cadastrada=%s ultima_tentativa=%s\r\n", rede ? "sim" : "nao", ult);
}
static void diag_gerar(void) {
    uint32_t partidas = 0, falhas = 0, ultfalha = 0;
    nvs_handle_t h;
    if (!nvs_open("nb88", NVS_READONLY, &h)) {
        nvs_get_u32(h, "partidas", &partidas); nvs_get_u32(h, "falhas", &falhas); nvs_get_u32(h, "ultfalha", &ultfalha);
        nvs_close(h);
    }
    const esp_partition_t *p = esp_ota_get_running_partition();
    gps_t g = gps_ler(); char s[200];
    diag[0] = 0;
    anexa(diag, sizeof diag, "DIAGNOSTICO GPS NB-88\r\nversao=%s particao=%s\r\n", VERSAO, p ? p->label : "?");
    // motivos: 1 ligou, 3 reinicio, 4 erro, 5-7 travou, 9 bateria fraca
    anexa(diag, sizeof diag, "partidas=%u falhas=%u ultima_falha=%u motivo_desta=%d\r\n",
          (unsigned)partidas, (unsigned)falhas, (unsigned)ultfalha, esp_reset_reason());
    anexa(diag, sizeof diag, "heap=%u heap_minimo=%u pilha_livre=%u\r\n", (unsigned)esp_get_free_heap_size(),
          (unsigned)esp_get_minimum_free_heap_size(), (unsigned)uxTaskGetStackHighWaterMark(NULL));
    anexa(diag, sizeof diag, "gps: bytes=%d frases=%d antena=%d chip=%.23s\r\n", g.bytes, g.frases, g.antena, g.ident);
    anexa(diag, sizeof diag, "satelites vistos/sinal maximo dB: gps=%d/%d beidou=%d/%d glonass=%d/%d galileo=%d/%d outros=%d/%d\r\n",
          g.v[0], g.f[0], g.v[1], g.f[1], g.v[2], g.f[2], g.v[3], g.f[3], g.v[4], g.f[4]);
    ceu_t c = ceu_ler();
    anexa(diag, sizeof diag, "satelites em uso: gps=%d beidou=%d glonass=%d galileo=%d outros=%d informado=%d pdop=%.1f vdop=%.1f\r\n",
          c.nuso[0], c.nuso[1], c.nuso[2], c.nuso[3], c.nuso[4], c.tem_gsa, c.pdop, c.vdop);
    anexa(diag, sizeof diag, "ajustes: brilho=%d apaga=%d termica=%d pontos=%d areas=%d nomes=%d\r\n",
          brilho, apaga, termica, pontos.n, areas.n, nlista);
    diag_sistema();
    anexa(diag, sizeof diag, "teclas:");
    for (int i = 0; i < N_TECLAS; i++) anexa(diag, sizeof diag, " %d=%04X", i, mapa[i]);
    estado_agora(s, sizeof s);
    anexa(diag, sizeof diag, "\r\nagora: %s", s);
    registros_ler();
    anexa(diag, sizeof diag, "registros salvos na tela DIAGNOSTICO:\r\n%s", registros);
}
static void tela_teste(void) {
    int64_t ub = 0;
    ret(0, 0, 240, 320, PRETO);
    for (;;) {
        int m = ler_tecla();
        if (esp_timer_get_time() - ub > 1000000) { ub = esp_timer_get_time(); barra(); }
        if (e(m, VOLTAR) || e(m, ESQ)) return;
        if (m && m == mapa[OK]) { int ok = registro_salvar(); aviso(ok ? "REGISTRO SALVO" : "ERRO AO SALVAR", ok ? VERDE : VERMELHO); ret(0, 0, 240, 320, PRETO); ub = 0; }
        texto(6, 298, "OK: SALVAR REGISTRO  VOLTAR: SAIR", 1, BRANCO, PRETO);
        char s[40]; gps_t g = gps_ler();
        cabecalho("DIAGNÓSTICO");
        snprintf(s, sizeof s, "TECLAS %04X ", teclas()); texto(6, 50, s, 2, BRANCO, PRETO);
        snprintf(s, sizeof s, "GPS FRASES %d ", g.frases); texto(6, 80, s, 2, BRANCO, PRETO);
        snprintf(s, sizeof s, "BYTES %d  VISTOS %d ", g.bytes, g.vistos); texto(6, 190, s, 1, BRANCO, PRETO);
        snprintf(s, sizeof s, "BAT %d MV ", bateria_volts()); texto(6, 110, s, 2, BRANCO, PRETO);
        snprintf(s, sizeof s, "G0:%d G11:%d G12:%d G16:%d", gpio_get_level(0), gpio_get_level(11),
                 gpio_get_level(12), gpio_get_level(16));
        texto(6, 150, s, 1, BRANCO, PRETO);
        snprintf(s, sizeof s, "P0:%02X ", aw_r(0x00)); texto(6, 170, s, 2, BRANCO, PRETO);
        vTaskDelay(15);
    }
}
static void gerar_arquivos(void) {
    arquivos_preparar();
    diag_gerar();
    v_diag = (virt_t){.fixo = diag}; virt_medir(&v_diag);
}
static void modo_pendrive(void) {
    static char txt[2048];
    txt[0] = 0;
    gerar_arquivos();
    anexa(txt, sizeof txt, "# Nomes dos pontos: um por linha, ate 30, com 18 letras cada.\r\n# Salve, ejete o disco e aperte VOLTAR no GPS.\r\n");
    for (int i = 0; i < nlista; i++) anexa(txt, sizeof txt, "%s\r\n", lista[i]);
    static const char *const nome[] = {"PONTOS.CSV", "AREAS.CSV", "PONTOS.KML", "DIAG.TXT"};
    virt_t *const conteudo[] = {&v_pontos, &v_areas, &v_kml, &v_diag};
    v_lista = (virt_t){.fixo = txt}; virt_medir(&v_lista);
    v_soma = (virt_t){.fixo = somar(nome, conteudo, 4)}; virt_medir(&v_soma);
    arquivo_t arq[] = {{"LISTA   TXT", &v_lista}, {"PONTOS  CSV", &v_pontos}, {"AREAS   CSV", &v_areas},
                       {"PONTOS  KML", &v_kml}, {"DIAG    TXT", &v_diag}, {"SHA256  TXT", &v_soma}};
    if (!disco_montar(arq, 6)) { aviso("SEM MEMÓRIA", VERMELHO); return; }
    ret(0, 0, 240, 320, PRETO); barra();
    cabecalho("MODO USB");
    linha_txt(240, BRANCO, "ATUALIZAR PELO APP");
    linha_txt(296, BRANCO, "VOLTAR: SAIR");
    usb_antes = -1; usb_pct = -1;
    if (!pendrive(usb_sair)) { disco_soltar(); aviso("ERRO NO USB", VERMELHO); return; }
    // so troca a lista se o arquivo voltou com pelo menos um nome
    char nova[MAXI][TAMI] = {0};
    static char lido[2048]; // outro buffer: txt ainda e o conteudo original do arquivo
    if (disco_perdas()) aviso("LISTA NÃO LIDA", AMARELO); // o computador gravou mais do que cabe guardar
    else if (disco_ler("LISTA   TXT", lido, sizeof lido) > 0) {
        int q = lista_ler(lido, nova);
        nvs_handle_t h;
        if (q > 0 && !nvs_open("nb88", NVS_READWRITE, &h)) {
            nvs_set_blob(h, "lista", nova, sizeof nova); nvs_set_i32(h, "nlista", q); nvs_commit(h); nvs_close(h);
            memcpy(lista, nova, sizeof lista); nlista = q; // vale sem reiniciar
        }
    }
    disco_soltar();
    while (teclas()) vTaskDelay(20);
}

// recorta o segmento na area do mapa (Liang-Barsky) e desenha o que sobrar
#define VX0 0
#define VX1 238
#define VY0 112
#define VY1 264
static void linha_mapa(double x0, double y0, double x1, double y1, uint16_t cor) {
    double dx = x1 - x0, dy = y1 - y0, t0 = 0, t1 = 1;
    double p[4] = {-dx, dx, -dy, dy}, q[4] = {x0 - VX0, VX1 - x0, y0 - VY0, VY1 - y0};
    for (int i = 0; i < 4; i++) {
        if (p[i] == 0) { if (q[i] < 0) return; continue; }
        double t = q[i] / p[i];
        if (p[i] < 0) { if (t > t1) return; if (t > t0) t0 = t; }
        else { if (t < t0) return; if (t < t1) t1 = t; }
    }
    linha((int)(x0 + t0 * dx), (int)(y0 + t0 * dy), (int)(x0 + t1 * dx), (int)(y0 + t1 * dy), cor);
}
// trocar o nome, trazer para a posicao atual ou apagar o ponto i; devolve 1 se apagou
static int editar_ponto(int i) {
    static const char *op[] = {"TROCAR NOME", "TRAZER PARA CÁ", "APAGAR"};
    int sel = 0;
    for (;;) {
        ret(0, 0, 240, 320, PRETO); barra();
        cabecalho("PONTO %02d", i + 1);
        linha_txt(60, BRANCO, "%s", nome_de(i));
        for (int k = 0; k < 3; k++) item(110 + k * 30, 28, op[k], k == sel);
        linha_txt(296, BRANCO, "OK    VOLTAR");
        int m;
        { int t_ = 0; do { vTaskDelay(20); m = ler_tecla(); if (++t_ % 50 == 0) barra(); } while (!m); }
        if (e(m, VOLTAR)) return 0;
        if (m == mapa[CIMA]) sel = (sel + 2) % 3;
        if (m == mapa[BAIXO]) sel = (sel + 1) % 3;
        if (m != mapa[OK]) continue;
        if (sel == 0) {
            int k = escolher_nome();
            if (k < 0) continue;
            char antigo[TAMI]; memcpy(antigo, nome_de(i), TAMI);
            if (!nome_por(i, lista[k])) aviso("NOMES DEMAIS", VERMELHO);
            else if (!pontos_salvar()) { nome_por(i, antigo); aviso("ERRO AO SALVAR", VERMELHO); }
            continue;
        }
        gps_t g = gps_ler();
        if (sel == 1 && !gps_bom(g)) { aviso("SEM SINAL BOM", VERMELHO); continue; }
        ret(0, 0, 240, 320, PRETO); barra();
        linha_txt(80, AMARELO, sel == 1 ? "MOVER O PONTO?" : "APAGAR O PONTO?");
        linha_txt(110, BRANCO, "%s", nome_de(i));
        linha_txt(220, AMARELO, "DIREITA: SIM");
        linha_txt(250, BRANCO, "VOLTAR: NÃO");
        int r;
        do { vTaskDelay(20); r = ler_tecla(); } while (!e(r, DIR) && !e(r, VOLTAR));
        if (e(r, VOLTAR)) continue;
        if (sel == 1) {
            pos_t antigo = pontos.p[i];
            g = gps_ler();
            if (!gps_bom(g)) { aviso("SEM SINAL BOM", VERMELHO); continue; }
            pontos.p[i] = (pos_t){g.lat, g.lon};
            if (!pontos_salvar()) { pontos.p[i] = antigo; aviso("ERRO AO SALVAR", VERMELHO); }
            else aviso("PONTO MOVIDO", VERDE);
        } else {
            ponto_tirar(i);
            if (!pontos_salvar()) aviso("ERRO AO SALVAR", VERMELHO);
            return 1;
        }
    }
}
// mapa dos pontos: setas rolam, lupa aproxima, OK edita o ponto mais perto do centro
// posicao do ponto i em metros a partir do primeiro (calculada na hora, para nao gastar RAM)
static double mapa_m(int i, int norte) { double x, y; em_metros(pontos.p[0], pontos.p[i], &x, &y); return norte ? y : x; }
#define MX(i) mapa_m(i, 0)
#define MY(i) mapa_m(i, 1)
static void mapa_pontos(void) {
    int ligar = 1, redesenha = 1, enquadrar = 1, zoom = 1, marcado = 0;
    double cx = 0, cy = 0, base = 1;
    usa_lupa = 1;
    for (;;) {
        int n = pontos.n;
        if (enquadrar) {
            double x0 = 0, x1 = 0, y0 = 0, y1 = 0;
            for (int i = 0; i < n; i++) {
                double ex = MX(i), ey = MY(i);
                x0 = fmin(x0, ex); x1 = fmax(x1, ex); y0 = fmin(y0, ey); y1 = fmax(y1, ey);
            }
            enquadrar = 0; zoom = 1; redesenha = 1;
            base = fmin(220 / fmax(x1 - x0, 20), 140 / fmax(y1 - y0, 20));
            cx = (x0 + x1) / 2; cy = (y0 + y1) / 2;
        }
        double esc = base * zoom;
        if (redesenha) { // as contas so sao refeitas quando a tela muda (sao muitas com a lista cheia)
            redesenha = 0;
            // o ponto marcado e o mais perto do centro da tela
            double perto = 0;
            marcado = 0;
            for (int i = 0; i < n; i++) {
                double d = hypot(MX(i) - cx, MY(i) - cy);
                if (!i || d < perto) { perto = d; marcado = i; }
            }
            ret(0, 0, 240, 320, PRETO); barra();
            cabecalho("MAPA  ZOOM %dX", zoom);
            if (!n) linha_txt(180, BRANCO, "NENHUM PONTO");
            else {
                int a = marcado, z = marcado + 1;
                while (a > 0 && !pontos.figura[a]) a--;
                while (z < n && !pontos.figura[z]) z++;
                linha_txt(48, VERDE, "%02d %s", marcado + 1, nome_de(marcado));
                if (z - a > 2) {
                    const pos_t *f = pontos.p + a;
                    double per = dist(f[z - a - 1], f[0]);
                    for (int i = 1; i < z - a; i++) per += dist(f[i - 1], f[i]);
                    linha_txt(68, BRANCO, "%.4f HA", area_m2(f, z - a) / 10000);
                    linha_txt(88, BRANCO, "PERÍMETRO %.0f M", per);
                }
                if (ligar) { // cada figura: os lados e, com 3 pontos ou mais, o fechamento
                    double xa = 0, ya = 0, xi = 0, yi = 0; int ini = 0;
                    for (int i = 0; i <= n; i++) {
                        int comeco = i == n || !i || pontos.figura[i];
                        if (comeco && i - ini > 2) linha_mapa(xa, ya, xi, yi, ini == a ? AMARELO : BRANCO);
                        if (i == n) break;
                        double x = 120 + (MX(i) - cx) * esc, y = 188 - (MY(i) - cy) * esc;
                        if (comeco) { ini = i; xi = x; yi = y; }
                        else linha_mapa(xa, ya, x, y, ini == a ? VERDE : BRANCO);
                        xa = x; ya = y;
                    }
                }
                for (int i = 0; i < n; i++) {
                    double x = 120 + (MX(i) - cx) * esc, y = 188 - (MY(i) - cy) * esc;
                    if (x >= 3 && x <= 236 && y >= VY0 + 3 && y <= VY1 - 3) {
                        int r = i == marcado ? 4 : 2;
                        ret((int)x - r, (int)y - r, 2 * r + 1, 2 * r + 1, i == marcado ? VERMELHO : BRANCO);
                    }
                }
                ret(114, 188, 13, 1, AMARELO); ret(120, 182, 1, 13, AMARELO); // centro
            }
            texto(6, 272, "SETAS: ROLAR      LUPA: ZOOM", 1, BRANCO, PRETO);
            texto(6, 285, "ALFINETE: PRÓXIMO  FOLHA: LINHAS", 1, BRANCO, PRETO);
            texto(6, 298, "OK: EDITAR PONTO  VOLTAR: SAIR", 1, BRANCO, PRETO);
        }
        int m = ler_tecla();
        if (e(m, VOLTAR)) break;
        if (m) {
            double passo = 50 / esc; // 50 pontos de tela por toque
            if (m == mapa[CIMA]) { cy += passo; redesenha = 1; }
            if (m == mapa[BAIXO]) { cy -= passo; redesenha = 1; }
            if (m == mapa[ESQ]) { cx -= passo; redesenha = 1; }
            if (m == mapa[DIR]) { cx += passo; redesenha = 1; }
            if (m == mapa[MAIS] && zoom < 64) { zoom *= 2; redesenha = 1; }
            if (m == mapa[MENOS] && zoom > 1) { zoom /= 2; redesenha = 1; }
            if (m == mapa[MENU]) { ligar = !ligar; redesenha = 1; }
            if (m == mapa[MARCAR] && n) { int k = (marcado + 1) % n; cx = MX(k); cy = MY(k); redesenha = 1; }
            if (m == mapa[OK] && n) {
                usa_lupa = 0;
                if (editar_ponto(marcado) || !marcado) enquadrar = 1; // o ponto 1 e a referencia das contas
                usa_lupa = 1; redesenha = 1;
            }
        }
        vTaskDelay(20);
    }
    usa_lupa = 0;
}
// contas de uma area por cantos refeitas depois de mexer num canto
static void forma_recalcular(int i) {
    static pos_t t[MAXVA];
    int nv = formas.nv[i], ini = forma_inicio(i);
    for (int k = 0; k < nv; k++) t[k] = forma_pos(ini + k);
    double per = dist(t[nv - 1], t[0]);
    for (int k = 1; k < nv; k++) per += dist(t[k - 1], t[k]);
    areas.a[i].m2 = area_m2(t, nv); areas.a[i].per = per; areas.a[i].n = nv;
}
static int editar_canto(int i, int c) { // c: canto dentro da medida; 1 se mudou
    static const char *op[] = {"TRAZER PARA CÁ", "APAGAR CANTO"};
    int sel = 0, k = forma_inicio(i) + c;
    for (;;) {
        ret(0, 0, 240, 320, PRETO); barra();
        cabecalho("CANTO %d DE %d", c + 1, formas.nv[i]);
        for (int o = 0; o < 2; o++) item(110 + o * 30, 28, op[o], o == sel);
        linha_txt(296, BRANCO, "OK    VOLTAR");
        int m;
        { int t_ = 0; do { vTaskDelay(20); m = ler_tecla(); if (++t_ % 50 == 0) barra(); } while (!m); }
        if (e(m, VOLTAR)) return 0;
        if (m == mapa[CIMA] || m == mapa[BAIXO]) sel = !sel;
        if (m != mapa[OK]) continue;
        gps_t g = gps_ler();
        if (sel == 0 && !gps_bom(g)) { aviso("SEM SINAL BOM", VERMELHO); continue; }
        if (sel == 1 && formas.nv[i] <= 3) { aviso("MÍNIMO 3 CANTOS", VERMELHO); continue; }
        ret(0, 0, 240, 320, PRETO); barra();
        linha_txt(80, AMARELO, sel == 0 ? "MOVER O CANTO?" : "APAGAR O CANTO?");
        linha_txt(110, BRANCO, "A ÁREA É REFEITA");
        linha_txt(220, AMARELO, "DIREITA: SIM");
        linha_txt(250, BRANCO, "VOLTAR: NÃO");
        int r;
        do { vTaskDelay(20); r = ler_tecla(); } while (!e(r, DIR) && !e(r, VOLTAR));
        if (e(r, VOLTAR)) continue;
        area_t antes = areas.a[i]; vert_t canto = formas.v[k];
        if (sel == 0) {
            g = gps_ler();
            if (!gps_bom(g)) { aviso("SEM SINAL BOM", VERMELHO); continue; }
            forma_canto_mudar(k, (pos_t){g.lat, g.lon});
        } else forma_canto_tirar(i, k);
        forma_recalcular(i);
        if (!areas_salvar()) { // desfaz
            if (sel == 0) formas.v[k] = canto; else forma_canto_repor(i, k, canto);
            areas.a[i] = antes;
            aviso("ERRO AO SALVAR", VERMELHO);
            continue;
        }
        aviso(sel == 0 ? "CANTO MOVIDO" : "CANTO APAGADO", VERDE);
        return 1;
    }
}
// desenho de uma medida salva: zoom, rolagem e, nas areas por cantos, mudar ou tirar um canto
static void tela_forma(int i) {
    static float X[MAXVA], Y[MAXVA];
    if (!formas.nv[i]) { aviso("SEM DESENHO SALVO", AMARELO); return; }
    int zoom = 1, marcado = 0, redesenha = 1, enquadrar = 1;
    double cx = 0, cy = 0, base = 1;
    usa_lupa = 1;
    for (;;) {
        area_t a = areas.a[i];
        int nv = formas.nv[i], ini = forma_inicio(i);
        int edita = a.modo == 1 && a.n == nv; // so as areas por cantos com todos os cantos guardados
        if (enquadrar) {
            double x, y, x0 = 0, x1 = 0, y0 = 0, y1 = 0;
            pos_t o = forma_pos(ini);
            for (int k = 0; k < nv; k++) {
                em_metros(o, forma_pos(ini + k), &x, &y);
                X[k] = x; Y[k] = y;
                x0 = fmin(x0, x); x1 = fmax(x1, x); y0 = fmin(y0, y); y1 = fmax(y1, y);
            }
            enquadrar = 0; zoom = 1; redesenha = 1;
            base = fmin(220 / fmax(x1 - x0, 20), 140 / fmax(y1 - y0, 20));
            cx = (x0 + x1) / 2; cy = (y0 + y1) / 2;
            if (marcado >= nv) marcado = 0;
        }
        double esc = base * zoom;
        if (redesenha) {
            redesenha = 0;
            ret(0, 0, 240, 320, PRETO); barra();
            cabecalho("DESENHO  ZOOM %dX", zoom);
            if (a.modo == 2) { linha_txt(48, VERDE, "ANDOU %.0f M", a.per); linha_txt(68, BRANCO, "%.3f KM", a.per / 1000); }
            else { linha_txt(48, VERDE, "%.4f HA", a.m2 / 10000); linha_txt(68, BRANCO, "PERÍMETRO %.0f M", a.per); }
            if (edita) linha_txt(88, BRANCO, "CANTO %d DE %d", marcado + 1, nv);
            else if (a.n > nv) linha_txt(88, BRANCO, "DESENHO RESUMIDO");
            else linha_txt(88, BRANCO, "%d PONTOS", nv);
            for (int k = 1; k < nv; k++)
                linha_mapa(120 + (X[k - 1] - cx) * esc, 188 - (Y[k - 1] - cy) * esc, 120 + (X[k] - cx) * esc, 188 - (Y[k] - cy) * esc, VERDE);
            if (a.modo != 2 && nv > 2) // fechamento
                linha_mapa(120 + (X[nv - 1] - cx) * esc, 188 - (Y[nv - 1] - cy) * esc, 120 + (X[0] - cx) * esc, 188 - (Y[0] - cy) * esc, AMARELO);
            for (int k = 0; k < nv; k++) {
                if (a.modo != 1 && k) continue; // andando: so o ponto de partida
                double x = 120 + (X[k] - cx) * esc, y = 188 - (Y[k] - cy) * esc;
                if (x >= 5 && x <= 234 && y >= VY0 + 5 && y <= VY1 - 5) {
                    int r = edita && k == marcado ? 4 : 2;
                    ret((int)x - r, (int)y - r, 2 * r + 1, 2 * r + 1, (edita && k == marcado) || (!edita && !k) ? VERMELHO : BRANCO);
                }
            }
            texto(6, 272, "SETAS: ROLAR      LUPA: ZOOM", 1, BRANCO, PRETO);
            if (edita) texto(6, 285, "ALFINETE: PRÓXIMO CANTO", 1, BRANCO, PRETO);
            texto(6, 298, edita ? "OK: EDITAR CANTO  VOLTAR: SAIR" : "VOLTAR: SAIR", 1, BRANCO, PRETO);
        }
        int m = ler_tecla();
        if (e(m, VOLTAR)) break;
        if (m) {
            double passo = 50 / esc;
            if (m == mapa[CIMA]) { cy += passo; redesenha = 1; }
            if (m == mapa[BAIXO]) { cy -= passo; redesenha = 1; }
            if (m == mapa[ESQ]) { cx -= passo; redesenha = 1; }
            if (m == mapa[DIR]) { cx += passo; redesenha = 1; }
            if (m == mapa[MAIS] && zoom < 64) { zoom *= 2; redesenha = 1; }
            if (m == mapa[MENOS] && zoom > 1) { zoom /= 2; redesenha = 1; }
            if (m == mapa[MARCAR] && edita) { marcado = (marcado + 1) % nv; cx = X[marcado]; cy = Y[marcado]; redesenha = 1; }
            if (m == mapa[OK] && edita) {
                usa_lupa = 0;
                if (editar_canto(i, marcado)) enquadrar = 1;
                usa_lupa = 1; redesenha = 1;
            }
        }
        vTaskDelay(20);
    }
    usa_lupa = 0;
}
// bateria em 5 gomos; carregando, os que faltam vao enchendo de baixo para cima
static void carga_gomos(int pct, int carga, int no_cabo, int quadro) {
    int cheios = (pct + 10) / 20;
    cheios = cheios > 5 || (no_cabo && !carga) ? 5 : cheios < 1 ? 1 : cheios;
    if (carga && cheios > 4) cheios = 4; // ainda carregando: o ultimo continua piscando
    int acesos = carga ? cheios + quadro % (6 - cheios) : cheios;
    uint16_t cor = !carga && pct <= 20 ? VERMELHO : VERDE;
    for (int i = 0; i < 5; i++) ret(72, 202 - i * 26, 96, 22, i < acesos ? (i < cheios ? cor : AMARELO) : PRETO);
}
// icone de bateria; o numero so aparece depois de um toque em LIGAR
static void carga_desenhar(int pct, int carga, int no_cabo, int com_numero) {
    ret(92, 74, 56, 10, BRANCO);                                    // polo
    ret(60, 84, 120, 6, BRANCO); ret(60, 228, 120, 6, BRANCO);      // contorno em 4 barras, sem piscar
    ret(60, 90, 6, 138, BRANCO); ret(174, 90, 6, 138, BRANCO);
    ret(0, 40, 240, 20, PRETO);
    if (carga) linha_txt(40, AMARELO, "CARREGANDO");
    else if (no_cabo) linha_txt(40, VERDE, "CARGA COMPLETA");
    ret(0, 250, 240, 20, PRETO);
    if (com_numero) linha_txt(250, BRANCO, "BATERIA %d%%", pct);
}
// ---- tela de abertura: globo, orbita com satelite, marcador e barra; uma tecla pula ----
static void elipse(int cx, int cy, int a, int b, double giro, uint16_t cor) {
    double c = cos(giro), s = sin(giro);
    int xa = 0, ya = 0;
    for (int i = 0; i <= 48; i++) {
        double t = i * 6.283185307 / 48, x = a * cos(t), y = b * sin(t);
        int px = cx + (int)lround(x * c - y * s), py = cy + (int)lround(x * s + y * c);
        if (i) linha(xa, ya, px, py, cor);
        xa = px; ya = py;
    }
}
static void disco(int cx, int cy, int r, uint16_t cor) {
    for (int y = -r; y <= r; y++) {
        int x = (int)sqrt((double)(r * r - y * y));
        ret(cx - x, cy + y, 2 * x + 1, 1, cor);
    }
}
static void centrado(int y, const char *s, int esc, uint16_t cor) {
    int letras = 0;
    for (const char *c = s; *c; c++) letras += (*c & 0xC0) != 0x80;
    texto(120 - letras * 3 * esc, y, s, esc, cor, PRETO);
}
static void abertura_desenhar(const char *titulo, char info[][40], int n) {
    ret(0, 0, 240, 320, PRETO);
    centrado(8, "CUSTOM FIRMWARE", 2, AMARELO);
    // estrelas
    static const uint8_t ceu[][2] = {{14, 30}, {52, 48}, {226, 34}, {221, 70}, {30, 112}, {190, 158}, {14, 170}, {160, 36}, {94, 34}};
    for (int i = 0; i < 9; i++) ret(ceu[i][0], ceu[i][1], 2, 2, BRANCO);
    // globo com meridianos e paralelos
    elipse(120, 96, 52, 52, 0, VERDE);
    elipse(120, 96, 22, 52, 0, VERDE);
    elipse(120, 96, 52, 18, 0, VERDE);
    linha(68, 96, 172, 96, VERDE);
    linha(120, 44, 120, 148, VERDE);
    // orbita inclinada e satelite
    elipse(120, 96, 88, 30, -0.42, AMARELO);
    int sx = 200, sy = 60;
    disco(sx, sy, 5, BRANCO);
    ret(sx - 17, sy - 3, 10, 6, AZUL); ret(sx + 8, sy - 3, 10, 6, AZUL);
    ret(sx - 7, sy, 15, 1, BRANCO);
    // marcador de posicao
    for (int i = 0; i < 20; i++) { int w = 13 - i * 13 / 20; ret(146 - w, 92 + i, 2 * w + 1, 1, VERMELHO); }
    disco(146, 86, 14, VERMELHO);
    disco(146, 86, 5, BRANCO);
    centrado(160, "LANDMETER", 3, BRANCO);
    centrado(194, titulo, 2, VERDE);
    ret(30, 218, 180, 1, AMARELO);
    for (int i = 0; i < n && i < 4; i++) centrado(224 + i * 13, info[i], 1, i ? BRANCO : AMARELO);
    centrado(292, "EDITADO POR ATHOS BORGES", 1, BRANCO);
    centrado(306, "VERSÃO " VERSAO, 1, BRANCO);
}
// o que mostrar na abertura e no desligamento
static int resumo(char info[][40], int desligando) {
    int n = 0;
    double ha = 0;
    for (int i = 0; i < areas.n; i++) ha += areas.a[i].m2 / 10000;
    if (desligando) {
        int min = (int)((esp_timer_get_time() - ligado_em) / 60000000);
        snprintf(info[n++], 40, "LIGADO POR %dH %02dMIN", min / 60, min % 60);
    }
    snprintf(info[n++], 40, "BATERIA %d%%", bateria_pct());
    snprintf(info[n++], 40, "%d PONTOS   %d ÁREAS", pontos.n, contar_areas(0) + contar_areas(1));
    if (ha > 0) snprintf(info[n++], 40, "TOTAL MEDIDO: %.2f HA", ha);
    else if (!desligando) snprintf(info[n++], 40, "VÁ PARA UM LOCAL ABERTO");
    return n;
}
// barrinha que enche em 5 segundos, na abertura e no desligamento
static void barra_progresso(int pode_pular) {
    ret(39, 278, 162, 10, BRANCO); ret(40, 279, 160, 8, PRETO);
    for (int i = 1; i <= 40; i++) {
        ret(42, 281, i * 156 / 40, 4, VERDE);
        vTaskDelay(pdMS_TO_TICKS(125));
        if (pode_pular && (teclas() & ~(1 << 13))) break;
    }
}
static void tela_abertura(void) {
    char info[4][40];
    abertura_desenhar("ZL190 PLUS", info, resumo(info, 0));
    while (teclas() & ~(1 << 13)) vTaskDelay(20);
    barra_progresso(1); // qualquer tecla (menos a de ligar) pula
    while (teclas()) vTaskDelay(20);
    ret(0, 0, 240, 320, PRETO);
}
static void tela_despedida(void) {
    char info[4][40];
    abertura_desenhar("DESLIGANDO", info, resumo(info, 1));
    barra_progresso(0);
}
// no cabo e "desligado": um toque em LIGAR mostra a carga, segurar liga
static void tela_carga(void) {
    int64_t acesa = esp_timer_get_time(), ult = 0, anima = 0, liga_desde = 0, ok_desde = 0; int apaga_luz = 0, numero = 0;
    int pct = 0, carga = 0, no_cabo = 0, quadro = 0;
    while (teclas() & ~(1 << 13)) vTaskDelay(20);
    if (!brilho) brilho = 1; // a tela da bateria precisa aparecer
    ret(0, 0, 240, 320, PRETO);
    linha_txt(296, BRANCO, "SEGURE LIGAR");
    brilho_aplicar();
    for (;;) {
        int k = teclas(); int64_t agora = esp_timer_get_time();
        if (k & (1 << 13)) {
            if (!liga_desde) liga_desde = agora;
            if (agora - liga_desde > 1500000) break;
        } else {
            if (liga_desde) { numero = 1; ult = 0; } // toque curto
            liga_desde = 0;
        }
        // saida de reserva: OK por 2 segundos
        if (mapa[OK] && k == mapa[OK]) { if (!ok_desde) ok_desde = agora; if (agora - ok_desde > 2000000) break; }
        else ok_desde = 0;
        if (k) { acesa = agora; if (apaga_luz) { apaga_luz = 0; ult = 0; brilho_aplicar(); } }
        if (!apaga_luz && agora - acesa > 15000000) {
            apaga_luz = 1; numero = 0;
            ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
            ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
        }
        if (!apaga_luz) {
            if (!ult || agora - ult > 2000000) {
                ult = agora;
                pct = bateria_pct(); carga = carregando(); no_cabo = cabo();
                carga_desenhar(pct, carga, no_cabo, numero);
            }
            if (!anima || agora - anima > 350000) { anima = agora; carga_gomos(pct, carga, no_cabo, quadro++); }
        }
        vTaskDelay(30);
    }
    p1 |= 0x10; aw_w(0x03, p1); // agora segura a energia
    ligado_em = esp_timer_get_time();
    tela_abertura();
}
static int confirmar(const char *titulo, const char *l1, const char *l2) { // DIREITA = sim
    ret(0, 0, 240, 320, PRETO); barra();
    linha_txt(40, VERMELHO, "%s", titulo);
    linha_txt(110, BRANCO, "%s", l1);
    linha_txt(134, BRANCO, "%s", l2);
    linha_txt(230, AMARELO, "DIREITA: SIM");
    linha_txt(260, BRANCO, "VOLTAR: NÃO");
    while (teclas()) vTaskDelay(20);
    int r;
    do { vTaskDelay(20); r = ler_tecla(); } while (!e(r, DIR) && !e(r, VOLTAR));
    return e(r, DIR);
}
// apaga os itens gravados; teclas e calibracao da bateria sao do aparelho e ficam
static int apagar_gravados(int tudo) {
    static const char *const chaves[] = {
        "apaga", "bateria", "brilho", "cor", "formato", "fuso", "intervalo", "lcdoff", "som", "tema", "termica", "passo", "preco", "luznivel", "luzqual", // ajustes
        "pontos", "nomes", "figuras", "areas", "lista", "nlista", "senhatxt", "redessid", "redesenha", "registros",
        "partidas", "falhas", "ultfalha", "senhawifi", "ultnet"};
    int n = tudo ? sizeof chaves / sizeof *chaves : 15; // os 15 primeiros sao os ajustes
    nvs_handle_t h;
    if (nvs_open("nb88", NVS_READWRITE, &h)) return 0;
    int ok = !tudo || dados_zerar();
    for (int i = 0; i < n; i++) {
        esp_err_t r = nvs_erase_key(h, chaves[i]);
        if (r && r != ESP_ERR_NVS_NOT_FOUND) ok = 0;
    }
    if (nvs_commit(h)) ok = 0;
    nvs_close(h);
    return ok;
}
static void modo_restauracao(void) {
    static const char *nome[] = {"REINICIAR", "AJUSTES DE FÁBRICA", "APAGAR TUDO", "VERSÃO DE FÁBRICA", "GRAVAR PELO FIO"};
    int sel = 0;
    for (;;) {
        int r = menu_escolher("RESTAURAR", nome, 5, &sel);
        if (r < 0) return;
        if (r == 4 && confirmar("GRAVAR PELO FIO?", "SÓ PARA QUEM VAI", "USAR O COMPUTADOR")) modo_gravacao();
        if (r == 0 && confirmar("REINICIAR?", "NADA É APAGADO", "")) esp_restart();
        if (r == 1 && confirmar("AJUSTES DE FÁBRICA?", "PONTOS E ÁREAS", "CONTINUAM SALVOS")) {
            if (apagar_gravados(0)) esp_restart();
            aviso("ERRO AO APAGAR", VERMELHO);
        }
        if (r == 2 && confirmar("APAGAR TUDO?", "PONTOS, ÁREAS E", "AJUSTES SOMEM") &&
            confirmar("TEM CERTEZA?", "NÃO TEM COMO", "RECUPERAR")) {
            if (apagar_gravados(1)) esp_restart();
            aviso("ERRO AO APAGAR", VERMELHO);
        }
        if (r == 3) {
            const esp_partition_t *f = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
            const esp_partition_t *atual = esp_ota_get_running_partition();
            if (!f || (atual && atual->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY)) aviso("JÁ É O DE FÁBRICA", AMARELO);
            else if (confirmar("VERSÃO DE FÁBRICA?", "VOLTA À VERSÃO", "GRAVADA PELO FIO")) {
                if (!esp_ota_set_boot_partition(f)) esp_restart();
                aviso("ERRO", VERMELHO);
            }
        }
    }
}
static void grupo_conexoes(int sel) {
    static const char *nome[] = {"WI-FI PELO CELULAR", "BAIXAR DA INTERNET", "MODO USB"};
    for (;;) {
        int r = menu_escolher("CONEXÕES", nome, 3, &sel);
        if (r < 0) return;
        if (r == 0) tela_atualizar(); else if (r == 1) tela_internet(); else modo_pendrive();
    }
}
static void grupo_aparelho(void) {
    static const char *nome[] = {"SOBRE O APARELHO", "DIAGNÓSTICO", "VERIFICAR MEMÓRIA", "RESTAURAR", "ENVIAR DIAGNÓSTICO"};
    int sel = 0;
    for (;;) {
        int r = menu_escolher("APARELHO", nome, 5, &sel);
        if (r < 0) return;
        if (r == 0) tela_versao(); else if (r == 1) tela_teste(); else if (r == 2) verificar_memoria(); else if (r == 3) modo_restauracao();
        else { so_diagnostico = 1; tela_atualizar(); so_diagnostico = 0; }
    }
}
static int grupo_navegar(void) { // 0 se saiu pela engrenagem na tela da posicao
    static const char *nome[] = {"IR ATÉ UM PONTO", "BÚSSOLA", "MINHA POSIÇÃO", "SATÉLITES"};
    int sel = 0;
    for (;;) {
        int r = menu_escolher("NAVEGAR", nome, 4, &sel);
        if (r < 0) return 1;
        if (r == 0) ir_ate(); else if (r == 1) tela_bussola(); else if (r == 3) tela_satelites();
        else if (!tela_gps(1)) return 0;
    }
}
/* ---------- extras: calendario, sol e lua ---------- */
static int bissexto(int a) { return (a % 4 == 0 && a % 100 != 0) || a % 400 == 0; }
static int dias_do_mes(int m, int a) {
    static const int dm[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return dm[m - 1] + (m == 2 && bissexto(a));
}
static int dia_da_semana(int d, int m, int a) { // 0 = domingo
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) a--;
    return (a + a / 4 - a / 100 + a / 400 + t[m - 1] + d) % 7;
}
static int dia_num(int a, int m, int d) { // dias desde 01/01/2000
    a -= m <= 2;
    int era = a / 400, yoe = a - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 730425;
}
static void dia_de(int num, int *a, int *m, int *d) {
    int z = num + 730425, era = z / 146097, doe = z - era * 146097;
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1; *m = mp < 10 ? mp + 3 : mp - 9; *a = yoe + era * 400 + (*m <= 2);
}
// instante (dia juliano) da fase numero q desde a lua nova de 06/01/2000: q%4 = 0 nova, 1 crescente,
// 2 cheia, 3 minguante. Formula de Meeus com os termos principais; erra poucos minutos.
static double lua_fase_dj(int q) {
    double k = q / 4.0, M = (2.5534 + 29.10535670 * k) * RAD, L = (201.5643 + 385.81693528 * k) * RAD,
           F = (160.7108 + 390.67050284 * k) * RAD, dj = 2451550.09766 + 29.530588861 * k, c;
    int f = ((q % 4) + 4) % 4;
    if (f == 0) c = -0.40720 * sin(L) + 0.17241 * sin(M) + 0.01608 * sin(2 * L) + 0.01039 * sin(2 * F) + 0.00739 * sin(L - M) - 0.00514 * sin(L + M);
    else if (f == 2) c = -0.40614 * sin(L) + 0.17302 * sin(M) + 0.01614 * sin(2 * L) + 0.01043 * sin(2 * F) + 0.00734 * sin(L - M) - 0.00515 * sin(L + M);
    else {
        double w = 0.00306 - 0.00038 * cos(M) + 0.00026 * cos(L);
        c = -0.62801 * sin(L) + 0.17172 * sin(M) - 0.01183 * sin(L + M) + 0.00862 * sin(2 * L) + 0.00804 * sin(2 * F) + 0.00454 * sin(L - M)
            + (f == 1 ? w : -w);
    }
    return dj + c;
}
static double dj_local(int num, double hora_local) { return num + 2451544.5 + (hora_local - fuso) / 24; } // 01/01/2000 0h UTC = 2451544,5
// ponto do ciclo da lua, de 0 (nova) a 1, numa hora local do dia
static double lua_ciclo(int num, double hora_local) {
    double t = dj_local(num, hora_local);
    int q = (int)floor((t - 2451550.09766) / 29.530588861 * 4) - 1;
    while (lua_fase_dj(q + 1) <= t) q++; // q: ultima fase que ja passou
    while (lua_fase_dj(q) > t) q--;
    double a = lua_fase_dj(q), b = lua_fase_dj(q + 1);
    return (((q % 4) + 4) % 4 + (t - a) / (b - a)) / 4;
}
// a lua muda de fase nesse dia (hora local)? devolve 0 nova, 1 crescente, 2 cheia, 3 minguante; -1 se nao
static int lua_vira(int num) {
    double t0 = dj_local(num, 0);
    int q = (int)floor((t0 - 2451550.09766) / 29.530588861 * 4);
    for (int k = q - 1; k <= q + 2; k++) {
        double t = lua_fase_dj(k);
        if (t >= t0 && t < t0 + 1) return ((k % 4) + 4) % 4;
    }
    return -1;
}
static void lua_marca(int cx, int cy, int fase, int sul) { // luazinha de 7 pontos
    static const int8_t w[] = {1, 2, 3, 3, 3, 2, 1};
    uint16_t clara = 0xFFE1, escura = tema ? 0x8410 : 0x4208;
    for (int y = -3; y <= 3; y++) {
        int l = w[y + 3];
        ret(cx - l, cy + y, 2 * l + 1, 1, fase == 2 ? clara : escura);
        if (fase == 1 || fase == 3) { // metade clara: no sul a crescente fica clara a esquerda
            int esquerda = (fase == 1) == (sul != 0);
            ret(esquerda ? cx - l : cx, cy + y, l + 1, 1, clara);
        }
    }
}
static void tela_calendario(void) {
    static const char *const MES[] = {"JANEIRO", "FEVEREIRO", "MARÇO", "ABRIL", "MAIO", "JUNHO", "JULHO",
                                      "AGOSTO", "SETEMBRO", "OUTUBRO", "NOVEMBRO", "DEZEMBRO"};
    gps_t g = gps_ler();
    int tem = g.d >= 1 && g.mes >= 1 && g.mes <= 12; // a data vem do GPS
    int m = tem ? g.mes : 1, a = tem ? 2000 + g.ano : 2027, desenhar = 1;
    ret(0, 0, 240, 320, PRETO);
    for (;;) {
        if (desenhar) {
            desenhar = 0;
            barra();
            cabecalho("%s %d", MES[m - 1], a);
            ret(0, 50, 240, 220, PRETO);
            for (int c = 0; c < 7; c++) { char l[2] = {"DSTQQSS"[c], 0}; texto(14 + c * 34, 56, l, 2, c ? AMARELO : VERMELHO, PRETO); }
            int col = dia_da_semana(1, m, a), lin = 0, n = dias_do_mes(m, a);
            for (int d = 1; d <= n; d++) {
                char t[12]; snprintf(t, sizeof t, "%2d", d);
                int x = 3 + col * 34, y = 86 + lin * 30;
                if (tem && d == g.d && m == g.mes && a == 2000 + g.ano) { // hoje
                    ret(x, y - 4, 32, 28, VERDE);
                    texto(x + 4, y, t, 2, sobre(), pintar(VERDE));
                } else texto(x + 4, y, t, 2, col ? BRANCO : VERMELHO, PRETO);
                int fase = lua_vira(dia_num(a, m, d));
                if (fase >= 0) lua_marca(x + 16, y + 23, fase, g.lat < 0);
                if (++col == 7) { col = 0; lin++; }
            }
            ret(0, 274, 240, 10, PRETO);
            texto(6, 274, tem ? "ESQ/DIR: MÊS      CIMA/BAIXO: ANO" : "SEM A DATA DO GPS: HOJE NÃO APARECE", 1, BRANCO, PRETO);
            texto(6, 298, "OK: HOJE             VOLTAR: SAIR", 1, BRANCO, PRETO);
        }
        int k;
        { int t_ = 0; do { vTaskDelay(20); k = ler_tecla(); if (++t_ % 50 == 0) barra(); } while (!k); }
        if (e(k, VOLTAR)) return;
        desenhar = 1;
        if (e(k, DIR)) { if (m < 12) m++; else if (a < 2099) { m = 1; a++; } }
        else if (e(k, ESQ)) { if (m > 1) m--; else if (a > 2000) { m = 12; a--; } }
        else if (k == mapa[CIMA]) a++;
        else if (k == mapa[BAIXO]) a--;
        else if (k == mapa[OK]) { g = gps_ler(); tem = g.d >= 1 && g.mes >= 1 && g.mes <= 12; if (tem) { m = g.mes; a = 2000 + g.ano; } }
        else desenhar = 0;
        if (a < 2000) a = 2000;
        if (a > 2099) a = 2099;
    }
}
// hora local (em horas, 0 a 24) em que o sol nasce (nascer = 1) ou se poe; -1 se nao acontece nesse dia
static double sol_hora(int dia_ano, double lat, double lon, int nascer) {
    double lh = lon / 15, t = dia_ano + ((nascer ? 6 : 18) - lh) / 24;
    double M = 0.9856 * t - 3.289;
    double L = fmod(M + 1.916 * sin(M * RAD) + 0.020 * sin(2 * M * RAD) + 282.634 + 720, 360);
    double ra = fmod(atan(0.91764 * tan(L * RAD)) / RAD + 360, 360);
    ra = (ra + floor(L / 90) * 90 - floor(ra / 90) * 90) / 15;
    double sd = 0.39782 * sin(L * RAD), cd = cos(asin(sd));
    double ch = (cos(90.833 * RAD) - sd * sin(lat * RAD)) / (cd * cos(lat * RAD));
    if (ch > 1 || ch < -1) return -1;
    double H = (nascer ? 360 - acos(ch) / RAD : acos(ch) / RAD) / 15;
    double ut = H + ra - 0.06571 * t - 6.622 - lh;
    return fmod(ut + fuso + 48, 24);
}
static void tela_sol_lua(void) {
    static const char *const FASE[] = {"NOVA", "CRESCENTE", "QUARTO CRESCENTE", "GIBOSA CRESCENTE",
                                       "CHEIA", "GIBOSA MINGUANTE", "QUARTO MINGUANTE", "MINGUANTE"};
    static const char *const VIRA[] = {"LUA NOVA", "QUARTO CRESCENTE", "LUA CHEIA", "QUARTO MINGUANTE"};
    static const char *const SEM[] = {"DOM", "SEG", "TER", "QUA", "QUI", "SEX", "SÁB"};
    int antes = -1, desl = 0; // desl: dias a frente (ou atras) de hoje
    ret(0, 0, 240, 320, PRETO);
    for (;;) {
        barra();
        cabecalho("SOL E LUA");
        gps_t g = gps_ler();
        int tem_data = g.d >= 1 && g.mes >= 1 && g.mes <= 12, tem_pos = g.lat != 0 || g.lon != 0;
        if (tem_data != antes) { antes = tem_data; ret(0, 50, 240, 244, PRETO); } // a data chegou: limpa o aviso
        if (!tem_data) {
            linha_txt(120, BRANCO, "AGUARDANDO A DATA");
            linha_txt(144, BRANCO, "DO GPS...");
        } else {
            int hoje = dia_num(2000 + g.ano, g.mes, g.d), num = hoje + desl, a, m, d;
            dia_de(num, &a, &m, &d);
            int dia_ano = num - dia_num(a, 1, 1) + 1;
            linha_txt(54, AMARELO, "%02d/%02d/%04d %s%s", d, m, a, SEM[dia_da_semana(d, m, a)], desl ? "" : " HOJE");
            if (!tem_pos) {
                linha_txt(76, BRANCO, "SEM POSIÇÃO AINDA");
                linha_txt(98, BRANCO, ""); linha_txt(120, BRANCO, "");
            } else {
                double n = sol_hora(dia_ano, g.lat, g.lon, 1), p = sol_hora(dia_ano, g.lat, g.lon, 0);
                if (n < 0 || p < 0) { linha_txt(76, BRANCO, "SOL NÃO NASCE OU"); linha_txt(98, BRANCO, "NÃO SE PÕE"); linha_txt(120, BRANCO, ""); }
                else {
                    int nm = (int)(n * 60 + 0.5) % 1440, pm = (int)(p * 60 + 0.5) % 1440, dur = (pm - nm + 1440) % 1440;
                    linha_txt(76, BRANCO, "SOL NASCE  %02d:%02d", nm / 60, nm % 60);
                    linha_txt(98, BRANCO, "SOL SE PÕE %02d:%02d", pm / 60, pm % 60);
                    linha_txt(120, BRANCO, "DIA DE %dH %02dMIN", dur / 60, dur % 60);
                }
            }
            // lua desse dia: agora, se for hoje; ao meio-dia nos outros dias
            double ciclo = lua_ciclo(num, desl ? 12 : g.h + g.min / 60.0), ang = ciclo * 6.283185307;
            linha_txt(146, AMARELO, "%s", FASE[(int)(ciclo * 8 + 0.5) % 8]);
            linha_txt(168, BRANCO, "ILUMINADA %.0f%%", (1 - cos(ang)) * 50);
            // as proximas quatro viradas de fase
            texto(6, 194, "PRÓXIMAS LUAS:", 1, AMARELO, PRETO);
            for (int k = num, lin = 0; lin < 4 && k < num + 40; k++) {
                int f = lua_vira(k);
                if (f < 0) continue;
                int a2, m2, d2; dia_de(k, &a2, &m2, &d2);
                char l[40]; snprintf(l, sizeof l, "%02d/%02d %s %-17s", d2, m2, SEM[dia_da_semana(d2, m2, a2)], VIRA[f]);
                texto(6, 208 + lin++ * 12, l, 1, BRANCO, PRETO);
            }
            // desenho: no hemisferio sul a parte clara fica do outro lado
            int cx = 212, cy = 224, r = 18, sul = g.lat < 0;
            for (int y = -r; y <= r; y++) {
                int w = (int)sqrt((double)(r * r - y * y)), corte = (int)lround(w * cos(ang));
                int x0 = ang < 3.141592654 ? corte : -w, x1 = ang < 3.141592654 ? w : -corte; // trecho claro
                if (sul) { int t = x0; x0 = -x1; x1 = -t; }
                ret(cx - w, cy + y, 2 * w + 1, 1, tema ? 0x8410 : 0x4208);
                if (x1 > x0) ret(cx + x0, cy + y, x1 - x0 + 1, 1, 0xFFE1); // amarelo que o tema claro nao troca
            }
            texto(6, 262, "ESQ/DIR: DIA      CIMA/BAIXO: SEMANA", 1, BRANCO, PRETO);
            texto(6, 276, "OK: HOJE", 1, BRANCO, PRETO);
        }
        linha_txt(296, BRANCO, "VOLTAR: SAIR");
        int k = 0;
        for (int t = 0; t < 1500 && !k; t++) { vTaskDelay(20); k = ler_tecla(); if (t % 50 == 49) barra(); } // refaz a cada 30 s
        if (e(k, VOLTAR)) return;
        if (e(k, DIR)) desl++; else if (e(k, ESQ)) desl--;
        else if (k == mapa[CIMA]) desl += 7; else if (k == mapa[BAIXO]) desl -= 7;
        else if (k == mapa[OK]) desl = 0;
        if (desl > 3650) desl = 3650;
        if (desl < -3650) desl = -3650;
    }
}
static void grupo_extras(void) {
    static const char *nome[] = {"LANTERNA", "CALENDÁRIO", "SOL E LUA", "COBRINHA"};
    int sel = 0;
    for (;;) {
        int r = menu_escolher("EXTRAS", nome, 4, &sel);
        if (r < 0) return;
        if (r == 0) tela_luz(); else if (r == 1) tela_calendario(); else if (r == 2) tela_sol_lua(); else cobrinha();
    }
}
static int numero_versao(const char *v) {
    int a = 0, b = 0, c = 0;
    sscanf(v, "%d.%d.%d", &a, &b, &c);
    return a * 1000000 + b * 1000 + c;
}
// Para onde da para voltar: a outra copia, se for mais antiga que esta, ler os dados gravados hoje (5.24 em
// diante) e nao for das versoes de teclado mudo; senao, a copia de fabrica. NULL se nao ha para onde ir.
static const esp_partition_t *versao_para_voltar(char *nome, size_t max) {
    const esp_partition_t *atual = esp_ota_get_running_partition(), *outra = esp_ota_get_next_update_partition(NULL);
    const esp_partition_t *fab = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    esp_app_desc_t d;
    if (outra && outra != atual && !esp_ota_get_partition_description(outra, &d)) {
        int n = numero_versao(d.version);
        if (n >= numero_versao("5.24") && n < numero_versao(VERSAO)) { snprintf(nome, max, "%.15s", d.version); return outra; }
    }
    if (fab && fab != atual && !esp_ota_get_partition_description(fab, &d)) { snprintf(nome, max, "%.15s", d.version); return fab; }
    return NULL;
}
// Ligar e continuar segurando o botao por 15 s volta para a versao anterior. Usa so o botao de ligar,
// para funcionar mesmo que o resto do teclado nao responda.
static void voltar_versao_pelo_botao(void) {
    if (esp_reset_reason() != ESP_RST_POWERON) return;
    int64_t t0 = esp_timer_get_time(); int antes = -1, avisou = 0;
    linha_txt(150, BRANCO, "LIGANDO..."); // a abertura so vem depois de soltar o botao
    while (teclas() & (1 << 13)) {
        int seg = (int)((esp_timer_get_time() - t0) / 1000000);
        if (seg >= 5) {
            if (!avisou) {
                char nome[16] = "";
                avisou = 1;
                ret(0, 0, 240, 320, PRETO);
                linha_txt(40, AMARELO, "VOLTAR DE VERSÃO");
                if (!versao_para_voltar(nome, sizeof nome)) {
                    linha_txt(110, BRANCO, "NÃO HÁ OUTRA");
                    linha_txt(134, BRANCO, "VERSÃO GUARDADA");
                    linha_txt(200, BRANCO, "SOLTE O BOTÃO");
                    while (teclas() & (1 << 13)) vTaskDelay(20);
                    break;
                }
                linha_txt(80, VERDE, "PARA A %s", nome);
                linha_txt(120, BRANCO, "CONTINUE SEGURANDO");
                linha_txt(144, BRANCO, "O BOTÃO DE LIGAR");
                linha_txt(190, BRANCO, "SOLTE PARA");
                linha_txt(214, BRANCO, "CANCELAR");
            }
            if (seg != antes && seg < 15) { antes = seg; linha_txt(260, VERDE, "FALTAM %d S", 15 - seg); }
            if (seg >= 15) {
                char nome[16];
                const esp_partition_t *alvo = versao_para_voltar(nome, sizeof nome);
                int ok = alvo && !esp_ota_set_boot_partition(alvo); // confere a assinatura da copia
                linha_txt(260, ok ? VERDE : VERMELHO, ok ? "VOLTANDO..." : "NÃO DEU PARA VOLTAR");
                while (teclas() & (1 << 13)) vTaskDelay(20);
                if (ok) esp_restart();
                vTaskDelay(2000);
                break;
            }
        }
        vTaskDelay(50);
    }
    ret(0, 0, 240, 320, PRETO);
}
void app_main(void) {
    expansor_init(); // primeiro: segura a energia
    // ligou do zero com o cabo presente e sem o botao apertado: so mostrar a carga
    int so_cabo = esp_reset_reason() == ESP_RST_POWERON && !(teclas() & (1 << 13)) && cabo();
    if (so_cabo) { p1 &= ~0x10; aw_w(0x03, p1); }
    tela_init();
    if (!so_cabo) voltar_versao_pelo_botao();
    adc_oneshot_unit_init_cfg_t u = {.unit_id = ADC_UNIT_1};
    adc_oneshot_chan_cfg_t cc = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&u, &adc));
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc, ADC_CHANNEL_1, &cc));
    adc_cali_curve_fitting_config_t cf = {.unit_id = ADC_UNIT_1, .atten = ADC_ATTEN_DB_12,
                                          .bitwidth = ADC_BITWIDTH_DEFAULT};
    ESP_ERROR_CHECK(adc_cali_create_scheme_curve_fitting(&cf, &cali));
    static const int entradas[] = {0, 11, 12, 16};
    for (int i = 0; i < 4; i++) gpio_set_direction(entradas[i], GPIO_MODE_INPUT);
    pontos_abrir();
    partida_contar();
    brilho_aplicar();
    teclas_iniciar();
    if (so_cabo) tela_carga();
    else if (esp_reset_reason() == ESP_RST_POWERON) tela_abertura(); // so ao ligar, nao ao reiniciar
    // ligar segurando BAIXO abre a restauracao, antes de tudo o mais
    if (mapa[BAIXO] && (teclas() & ~(1 << 13)) == mapa[BAIXO]) {
        ret(0, 0, 240, 320, PRETO);
        while (teclas()) vTaskDelay(20);
        modo_restauracao();
        ret(0, 0, 240, 320, PRETO);
    }
    xTaskCreate(gps_tarefa, "gps", 6144, NULL, 5, NULL);
    printf("MAPA");
    for (int i = 0; i < N_TECLAS; i++) printf(" %d=%04X", i, mapa[i]);
    printf("\n");
    // versao recem-recebida pelo Wi-Fi: avisa que precisa de uma tecla para ficar
    esp_ota_img_states_t estado;
    if (!esp_ota_get_state_partition(esp_ota_get_running_partition(), &estado) && estado == ESP_OTA_IMG_PENDING_VERIFY) {
        ret(0, 0, 240, 320, PRETO);
        linha_txt(60, VERDE, "ATUALIZADO: %s", VERSAO);
        linha_txt(120, AMARELO, "APERTE A TECLA OK");
        linha_txt(144, AMARELO, "PARA CONFIRMAR");
        linha_txt(200, BRANCO, "SEM ISSO, O GPS");
        linha_txt(224, BRANCO, "VOLTA SOZINHO PARA");
        linha_txt(248, BRANCO, "A VERSÃO ANTERIOR");
        // So vale uma tecla do teclado, solta e apertada de novo: o botao de ligar nao serve. Se o teclado
        // da versao nova nao funcionar, em 90 s a versao anterior volta sem ninguem precisar apertar nada.
        int64_t t0 = esp_timer_get_time(); int falta_antes = -1, solto = 0;
        for (;;) {
            int m = teclas() & ~(1 << 13);
            if (!m) solto = 1;
            else if (solto && tecla_conhecida(m)) {
                vTaskDelay(40);
                if ((teclas() & ~(1 << 13)) == m) { esp_ota_mark_app_valid_cancel_rollback(); while (teclas() & ~(1 << 13)) vTaskDelay(20); break; }
            }
            int falta = 90 - (int)((esp_timer_get_time() - t0) / 1000000);
            if (falta <= 0) {
                linha_txt(286, VERMELHO, "VOLTANDO...");
                vTaskDelay(1500);
                esp_ota_mark_app_invalid_rollback_and_reboot(); // so retorna se nao houver para onde voltar
                break;
            }
            if (falta != falta_antes) { falta_antes = falta; linha_txt(286, BRANCO, "FALTAM %d S", falta); }
            vTaskDelay(20);
        }
        ret(0, 0, 240, 320, PRETO);
    }
    // dois menus: o alfinete (medir e posicao) e a engrenagem (o resto, em grupos)
    static const char *medir_nome[] = {"MARCAR PONTO", "MAPA DOS PONTOS", "ÁREA ANDANDO", "ÁREA POR CANTOS",
                                       "DISTÂNCIA ANDANDO", "ALTURA E DECLIVE", "NAVEGAR"};
    static const char *menu_nome[] = {"MEUS DADOS", "CONEXÕES", "AJUSTES", "APARELHO", "EXTRAS", "DESLIGAR"};
    int pin = tela_gps(0); // liga ja mostrando o sinal
    int sel_medir = 0, sel_menu = 0;
    for (;;) {
        int r = pin ? menu_escolher("MEDIR", medir_nome, 7, &sel_medir) : menu_escolher("MENU", menu_nome, 6, &sel_menu);
        if (r == -1) { pin = tela_gps(0); continue; } // volta a tela inicial
        if (r == -2) { tela_salvos(); continue; }
        if (r == -3) { pin = !pin; if (!pin) sel_menu = 0; continue; } // alfinete: abre ou troca
        if (r == -4) { if (pin) pin = 0; else pin = tela_gps(0); continue; }
        if (pin) {
            if (r == 0) marcar();
            else if (r == 1) mapa_pontos();
            else if (r == 2) medir(0);
            else if (r == 3) medir(1);
            else if (r == 4) medir(2);
            else if (r == 5) tela_declive();
            else pin = grupo_navegar();
        } else {
            if (r == 0) tela_salvos();
            else if (r == 1) grupo_conexoes(0);
            else if (r == 2) tela_ajustes();
            else if (r == 3) grupo_aparelho();
            else if (r == 4) grupo_extras();
            else desligar();
        }
    }
}
