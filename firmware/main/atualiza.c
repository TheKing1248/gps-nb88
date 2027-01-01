#include <stdio.h>
#include <string.h>
#include "atualiza.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "tusb.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "nvs.h"
#include "esp_wifi.h"
#include "mbedtls/sha256.h"

static volatile int progresso = -1;
static const char *volatile erro;
static httpd_handle_t servidor;
static esp_netif_t *interface;
static int radio_iniciado;
static int rede_base(void) { // 0 se ok; chamar de novo nao e erro
    if (esp_netif_init()) return 1;
    esp_err_t e = esp_event_loop_create_default();
    return e && e != ESP_ERR_INVALID_STATE;
}

// 8 a 19 letras maiusculas ou numeros: e o que a tela do aparelho consegue mostrar
static int senha_ok(const char *s) {
    size_t n = strnlen(s, 20);
    if (n < 8 || n > 19) return 0;
    for (size_t i = 0; i < n; i++)
        if (!((s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9'))) return 0;
    return 1;
}

const char *somar(const char *const *nomes, const char *const *textos, int n) {
    static char s[400];
    size_t k = 0;
    s[0] = 0;
    for (int i = 0; i < n && i < 4; i++) {
        unsigned char h[32];
        mbedtls_sha256((const unsigned char *)textos[i], strlen(textos[i]), h, 0);
        for (int j = 0; j < 32 && k < sizeof s; j++) k += snprintf(s + k, sizeof s - k, "%02x", h[j]);
        if (k < sizeof s) k += snprintf(s + k, sizeof s - k, "  %s\n", nomes[i]);
    }
    return s;
}

static const char PAGINA[] =
    "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
    "<title>GPS LandMeter</title><body style='font-family:sans-serif;padding:16px'>"
    "<p style='font-size:20px'><a href=/diagnostico.txt>Diagnóstico</a> do aparelho (para pedir melhorias)</p><h2>Baixar os dados</h2><p><a href=/pontos.csv>Pontos (planilha)</a><p><a href=/areas.csv>Áreas (planilha)</a>"
    "<p><a href=/pontos.kml>Pontos no mapa (Google Earth)</a><p><a href=/sha256.txt>Códigos de conferência (SHA-256)</a><hr><h2>Atualizar o GPS</h2><p>Escolha o arquivo <b>nb88.bin</b>.</p>"
    "<input type=file id=a accept=.bin><p><button onclick=e() style='font-size:20px'>Enviar</button></p>"
    "<p id=s></p><hr><h2>Trocar a senha do Wi-Fi</h2><p>8 a 19 letras ou números.</p>"
    "<input id=n maxlength=19 autocapitalize=characters autocomplete=off> <button onclick=t()>Salvar senha</button><p id=r></p>"
    "<hr><h2>Rede com internet</h2><p>Para o GPS baixar as atualizações sozinho (Wi-Fi de 2,4 GHz).</p>"
    "<p><input id=g maxlength=32 placeholder='Nome da rede' autocomplete=off><p><input id=h type=password maxlength=63 placeholder='Senha da rede'>"
    "<p><button onclick=w()>Salvar rede</button><p id=q></p><script>"
    "function w(){fetch('/rede',{method:'POST',body:g.value+'\\n'+h.value}).then(x=>x.text()).then(x=>q.textContent=x)"
    ".catch(()=>q.textContent='Falhou a conexao')}"
    "function t(){fetch('/senha',{method:'POST',body:n.value.toUpperCase()}).then(q=>q.text()).then(x=>r.textContent=x)"
    ".catch(()=>r.textContent='Falhou a conexao')}"
    "function e(){var f=a.files[0];if(!f)return;var x=new XMLHttpRequest();x.open('POST','/atualizar');"
    "x.upload.onprogress=function(p){s.textContent='Enviando '+Math.round(p.loaded*100/p.total)+'%'};"
    "x.onload=function(){s.textContent=x.responseText};"
    "x.onerror=function(){s.textContent='Falhou a conexao'};x.send(f)}"
    "</script>";

static const char *instalada = "?";
static esp_err_t pagina(httpd_req_t *r) {
    httpd_resp_set_type(r, "text/html");
    char v[64];
    snprintf(v, sizeof v, "<p>Versão instalada: <b>%s</b>", instalada);
    httpd_resp_sendstr_chunk(r, PAGINA);
    httpd_resp_sendstr_chunk(r, v);
    return httpd_resp_sendstr_chunk(r, NULL);
}

typedef struct { const char *uri, *tipo, *anexo, *texto; } baixar_t;
static baixar_t dados[4] = {
    {"/pontos.csv", "text/csv; charset=utf-8", "attachment; filename=pontos.csv", NULL},
    {"/areas.csv", "text/csv; charset=utf-8", "attachment; filename=areas.csv", NULL},
    {"/pontos.kml", "application/vnd.google-earth.kml+xml", "attachment; filename=pontos.kml", NULL},
    {"/diagnostico.txt", "text/plain; charset=utf-8", "attachment; filename=diagnostico.txt", NULL},
};
static volatile int diag_baixado;
int atualiza_diag_baixado(void) { return diag_baixado; }
static esp_err_t baixar(httpd_req_t *r) {
    const baixar_t *d = r->user_ctx;
    if (d == &dados[3]) diag_baixado = 1;
    httpd_resp_set_type(r, d->tipo);
    httpd_resp_set_hdr(r, "Content-Disposition", d->anexo);
    return httpd_resp_send(r, d->texto, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t trocar_senha(httpd_req_t *r) {
    char s[20] = {0};
    size_t total = r->content_len, lido = 0;
    httpd_resp_set_type(r, "text/plain; charset=utf-8");
    if (total >= sizeof s) total = 0;
    while (lido < total) {
        int k = httpd_req_recv(r, s + lido, total - lido);
        if (k <= 0) return ESP_FAIL;
        lido += k;
    }
    if (!total || !senha_ok(s)) {
        httpd_resp_set_status(r, "400 Bad Request");
        httpd_resp_sendstr(r, "Use de 8 a 19 letras (sem acento) ou números.");
        return ESP_FAIL;
    }
    nvs_handle_t n;
    int ok = 0;
    if (!nvs_open("nb88", NVS_READWRITE, &n)) { ok = !nvs_set_str(n, "senhatxt", s) && !nvs_commit(n); nvs_close(n); }
    return httpd_resp_sendstr(r, ok ? "Senha salva. Vale na próxima vez que abrir o WI-FI no GPS." : "Não consegui salvar.");
}

// rede da casa: corpo "nome\nsenha"; a senha nunca e devolvida nem mostrada
static esp_err_t salvar_rede(httpd_req_t *r) {
    char s[100] = {0};
    size_t total = r->content_len, lido = 0;
    httpd_resp_set_type(r, "text/plain; charset=utf-8");
    if (total >= sizeof s) total = 0;
    while (lido < total) {
        int k = httpd_req_recv(r, s + lido, total - lido);
        if (k <= 0) return ESP_FAIL;
        lido += k;
    }
    char *senha = strchr(s, '\n');
    if (senha) *senha++ = 0;
    size_t nn = strlen(s), ns = senha ? strlen(senha) : 0;
    if (!senha || nn < 1 || nn > 32 || (ns && (ns < 8 || ns > 63))) {
        httpd_resp_set_status(r, "400 Bad Request");
        httpd_resp_sendstr(r, "Informe o nome da rede e a senha (8 a 63 caracteres).");
        return ESP_FAIL;
    }
    nvs_handle_t n;
    int ok = 0;
    if (!nvs_open("nb88", NVS_READWRITE, &n)) {
        ok = !nvs_set_str(n, "redessid", s) && !nvs_set_str(n, "redesenha", senha) && !nvs_commit(n);
        nvs_close(n);
    }
    memset(s, 0, sizeof s);
    return httpd_resp_sendstr(r, ok ? "Rede salva. No GPS, use BAIXAR DA INTERNET." : "Não consegui salvar.");
}

static esp_err_t falha(httpd_req_t *r, const char *motivo) {
    erro = motivo; progresso = -1;
    httpd_resp_set_status(r, "400 Bad Request");
    httpd_resp_sendstr(r, motivo);
    return ESP_FAIL; // fecha a conexao sem ler o resto
}

static esp_err_t receber(httpd_req_t *r) {
    static char buf[2048];
    const size_t cab = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t);
    const esp_partition_t *p = esp_ota_get_next_update_partition(NULL);
    size_t total = r->content_len, lido = 0;
    erro = NULL;
    if (!p || total < cab || total > p->size) return falha(r, "Tamanho de arquivo invalido");
    progresso = 0; // ja conta como envio: VOLTAR nao interrompe pela metade
    esp_ota_handle_t h = 0;
    int aberto = 0, esperas = 0;
    while (lido < total) {
        size_t n = 0, quer = total - lido < sizeof buf ? total - lido : sizeof buf;
        while (n < quer) { // enche o bloco antes de gravar (o primeiro precisa do cabecalho inteiro)
            int k = httpd_req_recv(r, buf + n, quer - n);
            if (k == HTTPD_SOCK_ERR_TIMEOUT && ++esperas < 6) continue;
            if (k <= 0) { if (aberto) esp_ota_abort(h); return falha(r, "Envio interrompido"); }
            n += k; esperas = 0;
        }
        if (!aberto) {
            esp_app_desc_t d;
            memcpy(&d, buf + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t), sizeof d);
            if ((uint8_t)buf[0] != ESP_IMAGE_HEADER_MAGIC || strncmp(d.project_name, esp_app_get_description()->project_name, sizeof d.project_name))
                return falha(r, "Este arquivo nao e deste GPS");
            progresso = 0; // apagar a memoria demora: ja conta como envio
            if (esp_ota_begin(p, total, &h)) return falha(r, "Nao consegui preparar a memoria");
            aberto = 1;
        }
        if (esp_ota_write(h, buf, n)) { esp_ota_abort(h); return falha(r, "Erro ao gravar"); }
        lido += n;
        progresso = (int)((uint64_t)lido * 99 / total);
    }
    if (esp_ota_end(h)) return falha(r, "Arquivo corrompido ou sem a assinatura certa");
    if (esp_ota_set_boot_partition(p)) return falha(r, "Nao consegui ativar a nova versao");
    httpd_resp_sendstr(r, "Arquivo conferido (SHA-256 e assinatura) e gravado. O GPS vai reiniciar. Quando a tela do GPS voltar, APERTE UMA TECLA para confirmar.");
    progresso = 100;
    return ESP_OK;
}

// entrar no radio nao basta: o endereco so e entregue depois que a senha confere
static volatile int com_ip;
static void na_rede(void *arg, esp_event_base_t base, int32_t id, void *dado) {
    if (base == IP_EVENT) com_ip = 1;
    else { wifi_sta_list_t l; if (!esp_wifi_ap_get_sta_list(&l) && !l.num) com_ip = 0; }
}
const char *atualiza_iniciar(char senha[20], const char *versao, const char *pontos, const char *areas, const char *kml, const char *diag) {
    instalada = versao;
    dados[0].texto = pontos; dados[1].texto = areas; dados[2].texto = kml; dados[3].texto = diag;
    if (rede_base() || !(interface = esp_netif_create_default_wifi_ap())) return "REDE";
    if (esp_event_handler_register(IP_EVENT, IP_EVENT_AP_STAIPASSIGNED, na_rede, NULL) ||
        esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_STADISCONNECTED, na_rede, NULL)) return "REDE";
    wifi_init_config_t ini = WIFI_INIT_CONFIG_DEFAULT();
    ini.nvs_enable = 0;
    if (esp_wifi_init(&ini)) return "SEM MEMÓRIA";
    radio_iniciado = 1;
    if (esp_wifi_set_mode(WIFI_MODE_AP) || esp_wifi_start()) return "RÁDIO";
    // senha sorteada uma unica vez (com o radio ligado) ou escolhida pela pagina; fica guardada
    nvs_handle_t n; size_t tam = 20;
    if (nvs_open("nb88", NVS_READWRITE, &n)) return "MEMÓRIA";
    if (nvs_get_str(n, "senhatxt", senha, &tam) || !senha_ok(senha)) {
        uint32_t num = 0;
        if (nvs_get_u32(n, "senhawifi", &num) || num >= 100000000u) num = esp_random() % 100000000u;
        snprintf(senha, 20, "%08u", (unsigned)num);
        if (nvs_set_str(n, "senhatxt", senha) || nvs_commit(n)) { nvs_close(n); return "MEMÓRIA"; }
    }
    nvs_close(n);
    wifi_config_t c = {.ap = {.ssid = "LandMeter-GPS", .channel = 6, .max_connection = 1, .authmode = WIFI_AUTH_WPA2_PSK}};
    memcpy(c.ap.password, senha, strlen(senha)); // no maximo 19
    if (esp_wifi_set_config(WIFI_IF_AP, &c)) return "CONFIGURAÇÃO";
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192; cfg.max_uri_handlers = 12; cfg.max_open_sockets = 3; cfg.lru_purge_enable = true;
    httpd_handle_t s;
    if (httpd_start(&s, &cfg)) return "SERVIDOR";
    servidor = s;
    httpd_uri_t g = {.uri = "/", .method = HTTP_GET, .handler = pagina};
    httpd_uri_t u = {.uri = "/atualizar", .method = HTTP_POST, .handler = receber};
    httpd_uri_t t = {.uri = "/senha", .method = HTTP_POST, .handler = trocar_senha};
    httpd_register_uri_handler(s, &g); httpd_register_uri_handler(s, &u); httpd_register_uri_handler(s, &t);
    httpd_uri_t w = {.uri = "/rede", .method = HTTP_POST, .handler = salvar_rede};
    httpd_register_uri_handler(s, &w);
    static const char *const nome[] = {"pontos.csv", "areas.csv", "pontos.kml", "diagnostico.txt"};
    const char *texto[] = {pontos, areas, kml, diag};
    static baixar_t conferencia = {"/sha256.txt", "text/plain; charset=utf-8", "attachment; filename=sha256.txt", NULL};
    conferencia.texto = somar(nome, texto, 4);
    httpd_uri_t c256 = {.uri = conferencia.uri, .method = HTTP_GET, .handler = baixar, .user_ctx = &conferencia};
    httpd_register_uri_handler(s, &c256);
    for (int i = 0; i < 4; i++) {
        httpd_uri_t a = {.uri = dados[i].uri, .method = HTTP_GET, .handler = baixar, .user_ctx = &dados[i]};
        httpd_register_uri_handler(s, &a);
    }
    return NULL;
}
int atualiza_conectado(void) { wifi_sta_list_t l; return com_ip && !esp_wifi_ap_get_sta_list(&l) && l.num > 0; }
int atualiza_progresso(void) { return progresso; }
const char *atualiza_erro(void) { return erro; }

/* ---------- atualizacao pela internet (GitHub) ---------- */
#define URL_GITHUB "https://github.com/TheKing1248/gps-nb88/releases/latest/download/nb88.bin"

static volatile int casa_ip, casa_quedas;
static internet_t info;
const internet_t *internet_info(void) { return &info; }
static void na_casa(void *arg, esp_event_base_t base, int32_t id, void *dado) {
    if (base == IP_EVENT) {
        const ip_event_got_ip_t *g = dado;
        snprintf(info.ip, sizeof info.ip, IPSTR, IP2STR(&g->ip_info.ip));
        casa_ip = 1;
    } else {
        info.motivo = ((const wifi_event_sta_disconnected_t *)dado)->reason;
        info.quedas = ++casa_quedas;
        esp_wifi_connect();
    }
}
static void sinal_ler(void) {
    wifi_ap_record_t ap;
    if (!esp_wifi_sta_get_ap_info(&ap)) info.sinal = ap.rssi;
}
static int numero_versao(const char *v) {
    int a = 0, b = 0, c = 0;
    sscanf(v, "%d.%d.%d", &a, &b, &c);
    return a * 1000000 + b * 1000 + c;
}

const char *internet_atualizar(const char *versao, int (*passo)(const char *fase, int pct)) {
    char ssid[33] = "", senha[65] = "";
    size_t ts = sizeof ssid, tp = sizeof senha;
    nvs_handle_t n;
    if (!nvs_open("nb88", NVS_READONLY, &n)) {
        if (nvs_get_str(n, "redessid", ssid, &ts)) ssid[0] = 0;
        if (nvs_get_str(n, "redesenha", senha, &tp)) senha[0] = 0;
        nvs_close(n);
    }
    if (!ssid[0]) return "REDE NÃO CADASTRADA";
    memcpy(info.rede, ssid, sizeof info.rede);
    if (rede_base() || !(interface = esp_netif_create_default_wifi_sta())) return "ERRO NA REDE";
    if (esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, na_casa, NULL) ||
        esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, na_casa, NULL)) return "ERRO NA REDE";
    wifi_init_config_t ini = WIFI_INIT_CONFIG_DEFAULT();
    ini.nvs_enable = 0;
    if (esp_wifi_init(&ini)) return "SEM MEMÓRIA";
    radio_iniciado = 1;
    wifi_config_t c = {0};
    memcpy(c.sta.ssid, ssid, strnlen(ssid, 32));
    memcpy(c.sta.password, senha, strnlen(senha, 63));
    if (senha[0]) c.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK; // nao aceita rede falsa sem senha
    memset(senha, 0, sizeof senha);
    if (esp_wifi_set_mode(WIFI_MODE_STA) || esp_wifi_set_config(WIFI_IF_STA, &c) || esp_wifi_start() || esp_wifi_connect())
        return "ERRO NO RÁDIO";
    int64_t ini_t = esp_timer_get_time();
    while (!casa_ip) {
        if (passo("PROCURANDO A REDE", -1)) return "CANCELADO";
        if (esp_timer_get_time() - ini_t > 25000000) {
            if (info.motivo == WIFI_REASON_NO_AP_FOUND) return "REDE NÃO ACHADA";
            if (info.motivo == WIFI_REASON_AUTH_FAIL || info.motivo == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
                info.motivo == WIFI_REASON_AUTH_EXPIRE || info.motivo == WIFI_REASON_HANDSHAKE_TIMEOUT) return "SENHA ERRADA";
            return casa_quedas ? "NÃO CONECTOU" : "SEM RESPOSTA";
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    sinal_ler();
    passo("CONECTADO", -1);
    passo("FALANDO COM O GITHUB", -1);
    // o endereco de download do GitHub redireciona para um bem comprido: buffers maiores
    esp_http_client_config_t http = {.url = URL_GITHUB, .crt_bundle_attach = esp_crt_bundle_attach,
                                     .timeout_ms = 15000, .buffer_size = 4096, .buffer_size_tx = 4096};
    esp_https_ota_config_t cfg = {.http_config = &http};
    esp_https_ota_handle_t h = NULL;
    if (esp_https_ota_begin(&cfg, &h)) return "GITHUB SEM ACESSO";
    esp_app_desc_t d;
    if (esp_https_ota_get_img_desc(h, &d) ||
        strncmp(d.project_name, esp_app_get_description()->project_name, sizeof d.project_name)) {
        esp_https_ota_abort(h);
        return "ARQUIVO ERRADO";
    }
    d.version[sizeof d.version - 1] = 0;
    memcpy(info.nova, d.version, sizeof info.nova);
    if (numero_versao(d.version) <= numero_versao(versao)) { esp_https_ota_abort(h); return "JÁ ESTÁ ATUALIZADO"; }
    int total = esp_https_ota_get_image_size(h);
    esp_err_t e;
    while ((e = esp_https_ota_perform(h)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        info.lido_kb = esp_https_ota_get_image_len_read(h) / 1024; info.total_kb = total / 1024;
        sinal_ler();
        int pct = total > 0 ? (int)((int64_t)esp_https_ota_get_image_len_read(h) * 100 / total) : -1;
        if (passo("BAIXANDO", pct)) { esp_https_ota_abort(h); return "CANCELADO"; }
    }
    if (e || !esp_https_ota_is_complete_data_received(h)) { esp_https_ota_abort(h); return "DOWNLOAD FALHOU"; }
    if (esp_https_ota_finish(h)) return "ASSINATURA INVÁLIDA"; // confere a assinatura antes de ativar
    return NULL;
}

/* ---------- atualizacao pelo cabo USB (porta serial) ---------- */
// "NB88?\n" -> "NB88 versao"; "ENVIAR tamanho\n" -> "OK", dados em blocos de 4096 (um "." por bloco),
// e no fim "PRONTO" ou "ERRO motivo". A assinatura e o SHA-256 sao conferidos por esp_ota_end.
static void responder(const char *s) { tud_cdc_write_str(s); tud_cdc_write_flush(); }

void atualiza_parar(void) {
    if (servidor) { httpd_stop(servidor); servidor = NULL; }
    // sair dos eventos antes de parar, para nao tentar reconectar
    esp_event_handler_unregister(IP_EVENT, IP_EVENT_AP_STAIPASSIGNED, na_rede);
    esp_event_handler_unregister(WIFI_EVENT, WIFI_EVENT_AP_STADISCONNECTED, na_rede);
    esp_event_handler_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, na_casa);
    esp_event_handler_unregister(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, na_casa);
    if (radio_iniciado) { esp_wifi_stop(); esp_wifi_deinit(); radio_iniciado = 0; }
    if (interface) { esp_netif_destroy_default_wifi(interface); interface = NULL; }
    diag_baixado = 0; com_ip = 0; casa_ip = 0; casa_quedas = 0; progresso = -1; erro = NULL;
    memset(&info, 0, sizeof info);
}

int cabo_tratar(void) {
    static char linha[32]; static int nl;
    static uint8_t bloco[4096]; static size_t nb, total, lido;
    static esp_ota_handle_t h; static const esp_partition_t *p; static int recebendo;
    static int64_t ultimo;
    const size_t cab = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t);
    const char *motivo = NULL;
    if (recebendo && esp_timer_get_time() - ultimo > 10000000) motivo = "ERRO envio interrompido\n";
    while (!motivo && tud_cdc_available()) {
        ultimo = esp_timer_get_time();
        if (!recebendo) {
            int c = tud_cdc_read_char();
            if (c == '\r') continue;
            if (c != '\n') { if (nl < (int)sizeof linha - 1) linha[nl++] = c; else nl = 0; continue; }
            linha[nl] = 0; nl = 0;
            unsigned t = 0;
            if (!strcmp(linha, "NB88?")) {
                char r[48];
                snprintf(r, sizeof r, "NB88 %.31s\n", esp_app_get_description()->version);
                responder(r);
            } else if (sscanf(linha, "ENVIAR %u", &t) == 1) {
                p = esp_ota_get_next_update_partition(NULL);
                if (!p || t < cab || t > p->size) responder("ERRO tamanho invalido\n");
                else { total = t; lido = nb = 0; recebendo = 1; h = 0; progresso = 0; erro = NULL; responder("OK\n"); }
            }
            continue;
        }
        size_t falta = total - lido - nb, cabe = sizeof bloco - nb;
        nb += tud_cdc_read(bloco + nb, falta < cabe ? falta : cabe);
        if (nb < sizeof bloco && lido + nb < total) continue;
        if (!lido) {
            esp_app_desc_t d;
            memcpy(&d, bloco + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t), sizeof d);
            if (bloco[0] != ESP_IMAGE_HEADER_MAGIC || strncmp(d.project_name, esp_app_get_description()->project_name, sizeof d.project_name))
                { motivo = "ERRO arquivo nao e deste GPS\n"; break; }
            // apaga aos poucos, para a USB nao ficar parada
            if (esp_ota_begin(p, OTA_WITH_SEQUENTIAL_WRITES, &h)) { h = 0; motivo = "ERRO memoria\n"; break; }
        }
        if (esp_ota_write(h, bloco, nb)) { motivo = "ERRO ao gravar\n"; break; }
        lido += nb; nb = 0;
        progresso = (int)((uint64_t)lido * 99 / total);
        if (lido < total) { responder("."); continue; }
        recebendo = 0;
        int ruim = esp_ota_end(h); h = 0;
        if (ruim) motivo = "ERRO corrompido ou sem a assinatura certa\n";
        else if (esp_ota_set_boot_partition(p)) motivo = "ERRO nao ativou\n";
        else { progresso = 100; responder("PRONTO\n"); return 1; }
    }
    if (motivo) {
        if (h) esp_ota_abort(h);
        h = 0; recebendo = 0; progresso = -1; erro = "Falhou pelo cabo";
        tud_cdc_read_flush();
        responder(motivo);
    }
    return 0;
}
