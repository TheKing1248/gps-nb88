#include <stdio.h>
#include <string.h>
#include "dados.h"

#include <math.h>
pontos_t pontos;
areas_t areas;
formas_t formas;

int forma_inicio(int i) { int k = 0; for (int j = 0; j < i && j < MAXA; j++) k += formas.nv[j]; return k; }
pos_t forma_pos(int k) { return (pos_t){formas.v[k].lat / 1e7, formas.v[k].lon / 1e7}; }
static vert_t vert_de(pos_t p) { return (vert_t){(int32_t)lround(p.lat * 1e7), (int32_t)lround(p.lon * 1e7)}; }
void forma_por(int i, const pos_t *v, int n) {
    if (i < 0 || i >= MAXA) return;
    int q = n > MAXVA ? MAXVA : n;
    formas.nv[i] = 0;
    if (q < 2 || formas.n + q > MAXV) return;
    for (int k = 0; k < q; k++) formas.v[formas.n + k] = vert_de(v[q == n ? k : (int)((long long)k * (n - 1) / (q - 1))]);
    formas.nv[i] = q; formas.n += q;
}
void forma_tirar(int i) {
    if (i < 0 || i >= areas.n) return;
    int ini = forma_inicio(i), q = formas.nv[i];
    memmove(&formas.v[ini], &formas.v[ini + q], (formas.n - ini - q) * sizeof(vert_t));
    memmove(&formas.nv[i], &formas.nv[i + 1], areas.n - i - 1);
    formas.nv[areas.n - 1] = 0;
    formas.n -= q;
}
void forma_canto_mudar(int k, pos_t p) { if (k >= 0 && k < formas.n) formas.v[k] = vert_de(p); }
void forma_canto_tirar(int i, int k) {
    if (i < 0 || i >= MAXA || k < 0 || k >= formas.n || !formas.nv[i]) return;
    memmove(&formas.v[k], &formas.v[k + 1], (formas.n - k - 1) * sizeof(vert_t));
    formas.n--; formas.nv[i]--;
}
void forma_canto_repor(int i, int k, vert_t v) {
    if (i < 0 || i >= MAXA || k < 0 || k > formas.n || formas.n >= MAXV || formas.nv[i] >= MAXVA) return;
    memmove(&formas.v[k + 1], &formas.v[k], (formas.n - k) * sizeof(vert_t));
    formas.v[k] = v; formas.n++; formas.nv[i]++;
}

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
#define MARCA1 0x3144424Eu // "NBD1": ate a 5.21, sem o desenho das medidas
#define MARCA2 0x3244424Eu // "NBD2": 5.22 e 5.23, com o desenho; a conferencia nao cobria o cabecalho
#define MARCA 0x3344424Eu  // "NBD3": a conferencia cobre tambem o cabecalho
typedef struct { uint32_t marca, vez, npontos, nareas, crc, ncantos; } cab_t; // no NBD1 o cabecalho acaba em crc
#define CAB1 20

static uint32_t crc32(uint32_t c, const void *b, size_t n) {
    const uint8_t *p = b;
    c = ~c;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & -(c & 1));
    }
    return ~c;
}
// no NBD3 a conferencia comeca pelo proprio cabecalho (sem o campo crc)
static uint32_t cab_crc(const cab_t *c) {
    if (c->marca != MARCA) return 0;
    uint32_t t[5] = {c->marca, c->vez, c->npontos, c->nareas, c->ncantos};
    return crc32(0, t, sizeof t);
}
typedef struct { void *onde; size_t n; } parte_t;
static int partes(parte_t p[7], const cab_t *c) {
    uint32_t np = c->npontos, na = c->nareas;
    p[0] = (parte_t){pontos.p, np * sizeof(pos_t)};
    p[1] = (parte_t){pontos.nome, np};
    p[2] = (parte_t){pontos.figura, np};
    p[3] = (parte_t){pontos.nomes, sizeof pontos.nomes};
    p[4] = (parte_t){areas.a, na * sizeof(area_t)};
    if (c->marca == MARCA1) return 5;
    p[5] = (parte_t){formas.nv, na};
    p[6] = (parte_t){formas.v, c->ncantos * sizeof(vert_t)};
    return 7;
}
static int cab_ler(int copia, cab_t *c) {
    if (flash_ler(copia * COPIA, c, sizeof *c)) return 0;
    if (c->marca == MARCA1) c->ncantos = 0;
    else if (c->marca != MARCA && c->marca != MARCA2) return 0;
    return c->npontos <= MAXP && c->nareas <= MAXA && c->ncantos <= MAXV;
}
static void formas_zerar(void) { formas.n = 0; memset(formas.nv, 0, sizeof formas.nv); }
static int carregar(int copia, const cab_t *c) {
    parte_t p[7]; int q = partes(p, c);
    size_t onde = copia * COPIA + (c->marca == MARCA1 ? CAB1 : sizeof *c);
    uint32_t crc = cab_crc(c);
    for (int i = 0; i < q; i++) {
        if (p[i].n && flash_ler(onde, p[i].onde, p[i].n)) return 0;
        crc = crc32(crc, p[i].onde, p[i].n);
        onde += p[i].n;
    }
    if (crc != c->crc) return 0;
    pontos.n = c->npontos; areas.n = c->nareas;
    for (int i = 0; i < MAXN; i++) pontos.nomes[i][TAMI - 1] = 0;
    // o desenho so vale se a soma dos cantos bater; senao as medidas ficam, sem desenho
    uint32_t soma = 0;
    for (uint32_t i = 0; i < c->nareas; i++) soma += formas.nv[i] > MAXVA ? MAXV + 1 : formas.nv[i];
    if (c->marca == MARCA1 || soma != c->ncantos) formas_zerar();
    else { formas.n = c->ncantos; memset(formas.nv + c->nareas, 0, MAXA - c->nareas); }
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
    formas_zerar();
    return 0;
}
int dados_salvar(void) {
    int k = atual == 0; // grava na outra copia
    cab_t c = {MARCA, vez + 1, pontos.n, areas.n, 0, formas.n};
    parte_t p[7]; int q = partes(p, &c);
    c.crc = cab_crc(&c);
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
    if (flash_apagar(0, DADOS_AREA)) return 0; // as duas copias inteiras: nenhuma coordenada fica para tras
    atual = -1; vez = 0; pontos.n = areas.n = 0;
    formas_zerar();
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
