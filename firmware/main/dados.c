#include <stdio.h>
#include <string.h>
#include "dados.h"

pontos_t pontos;
areas_t areas;

const char *nome_de(int i) { return pontos.nomes[pontos.nome[i] % MAXN]; }
int nome_por(int i, const char *nome) {
    char usado[MAXN] = {0};
    int total = i < pontos.n ? pontos.n : i + 1;
    for (int k = 0; k < total; k++)
        if (k != i) usado[pontos.nome[k] % MAXN] = 1;
    int livre = -1;
    for (int k = 0; k < MAXN; k++) {
        if (usado[k] && !strncmp(pontos.nomes[k], nome, TAMI - 1)) { pontos.nome[i] = k; return 1; }
        if (!usado[k] && livre < 0) livre = k;
    }
    if (livre < 0) return 0;
    memset(pontos.nomes[livre], 0, TAMI);
    memcpy(pontos.nomes[livre], nome, strnlen(nome, TAMI - 1));
    pontos.nome[i] = livre;
    return 1;
}
void ponto_tirar(int i) {
    int resto = pontos.n - i - 1;
    if (pontos.figura[i] && resto) pontos.figura[i + 1] = 1; // a figura passa a comecar no seguinte
    memmove(&pontos.p[i], &pontos.p[i + 1], resto * sizeof(pos_t));
    memmove(&pontos.nome[i], &pontos.nome[i + 1], resto);
    memmove(&pontos.figura[i], &pontos.figura[i + 1], resto);
    pontos.n--;
}

/* ---------- gravacao ---------- */
#define COPIA (DADOS_AREA / 2)
#define MARCA 0x3144424Eu // "NBD1"
typedef struct { uint32_t marca, vez, npontos, nareas, crc; } cab_t;

static uint32_t crc32(uint32_t c, const void *b, size_t n) {
    const uint8_t *p = b;
    c = ~c;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & -(c & 1));
    }
    return ~c;
}
typedef struct { void *onde; size_t n; } parte_t;
static int partes(parte_t p[5], uint32_t np, uint32_t na) {
    p[0] = (parte_t){pontos.p, np * sizeof(pos_t)};
    p[1] = (parte_t){pontos.nome, np};
    p[2] = (parte_t){pontos.figura, np};
    p[3] = (parte_t){pontos.nomes, sizeof pontos.nomes};
    p[4] = (parte_t){areas.a, na * sizeof(area_t)};
    return 5;
}
static int cab_ler(int copia, cab_t *c) {
    return !flash_ler(copia * COPIA, c, sizeof *c) && c->marca == MARCA && c->npontos <= MAXP && c->nareas <= MAXA;
}
static int carregar(int copia, const cab_t *c) {
    parte_t p[5]; int q = partes(p, c->npontos, c->nareas);
    size_t onde = copia * COPIA + sizeof *c;
    uint32_t crc = 0;
    for (int i = 0; i < q; i++) {
        if (p[i].n && flash_ler(onde, p[i].onde, p[i].n)) return 0;
        crc = crc32(crc, p[i].onde, p[i].n);
        onde += p[i].n;
    }
    if (crc != c->crc) return 0;
    pontos.n = c->npontos; areas.n = c->nareas;
    for (int i = 0; i < MAXN; i++) pontos.nomes[i][TAMI - 1] = 0;
    return 1;
}
static int atual = -1; static uint32_t vez; // copia em uso
int dados_carregar(void) {
    cab_t c[2];
    int ok[2] = {cab_ler(0, &c[0]), cab_ler(1, &c[1])};
    int primeiro = ok[1] && (!ok[0] || c[1].vez > c[0].vez);
    for (int t = 0; t < 2; t++) {
        int k = t ? !primeiro : primeiro;
        if (ok[k] && carregar(k, &c[k])) { atual = k; vez = c[k].vez; return 1; }
    }
    pontos.n = areas.n = 0;
    memset(pontos.nomes, 0, sizeof pontos.nomes);
    return 0;
}
int dados_salvar(void) {
    int k = atual == 0; // grava na outra copia
    cab_t c = {MARCA, vez + 1, pontos.n, areas.n, 0};
    parte_t p[5]; int q = partes(p, c.npontos, c.nareas);
    size_t total = sizeof c;
    for (int i = 0; i < q; i++) { total += p[i].n; c.crc = crc32(c.crc, p[i].onde, p[i].n); }
    if (total > COPIA || flash_apagar(k * COPIA, (total + 4095) & ~(size_t)4095)) return 0;
    size_t onde = k * COPIA + sizeof c;
    for (int i = 0; i < q; i++) {
        if (p[i].n && flash_gravar(onde, p[i].onde, p[i].n)) return 0;
        onde += p[i].n;
    }
    if (flash_gravar(k * COPIA, &c, sizeof c)) return 0; // o cabecalho por ultimo
    atual = k; vez = c.vez;
    return 1;
}
int dados_zerar(void) {
    if (flash_apagar(0, 4096) || flash_apagar(COPIA, 4096)) return 0;
    atual = -1; vez = 0; pontos.n = areas.n = 0;
    return 1;
}

/* ---------- arquivos gerados linha a linha ---------- */
#define BOM "\xEF\xBB\xBF"
static int l_pontos(int i, char *s, size_t max) {
    if (!i) return snprintf(s, max, BOM "PONTO;NOME;LATITUDE;LONGITUDE\r\n");
    i--;
    return snprintf(s, max, "%d;%s;%.7f;%.7f\r\n", i + 1, nome_de(i), pontos.p[i].lat, pontos.p[i].lon);
}
static int l_areas(int i, char *s, size_t max) {
    if (!i) return snprintf(s, max, BOM "DATA;HORA;TIPO;HECTARES;ALQUEIRE_GO;M2;PERIMETRO_M;PONTOS\r\n");
    area_t x = areas.a[i - 1];
    return snprintf(s, max, "%02d/%02d/%02d;%02d:%02d;%s;%.4f;%.4f;%.0f;%.0f;%d\r\n", x.d, x.mes, x.ano,
                    x.h, x.min, x.modo == 2 ? "DISTANCIA" : x.modo ? "CANTOS" : "CAMINHADA", x.m2 / 10000, x.m2 / 48400, x.m2, x.per, x.n);
}
static int l_kml(int i, char *s, size_t max) {
    if (!i) return snprintf(s, max, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n<kml xmlns=\"http://www.opengis.net/kml/2.2\"><Document>\r\n");
    if (i > pontos.n) return snprintf(s, max, "</Document></kml>\r\n");
    i--;
    return snprintf(s, max, "<Placemark><name>%02d %s</name><Point><coordinates>%.7f,%.7f</coordinates></Point></Placemark>\r\n",
                    i + 1, nome_de(i), pontos.p[i].lon, pontos.p[i].lat);
}
virt_t v_pontos = {.linha = l_pontos}, v_areas = {.linha = l_areas}, v_kml = {.linha = l_kml};
void arquivos_preparar(void) {
    v_pontos.linhas = pontos.n + 1; v_areas.linhas = areas.n + 1; v_kml.linhas = pontos.n + 2;
    virt_medir(&v_pontos); virt_medir(&v_areas); virt_medir(&v_kml);
}
