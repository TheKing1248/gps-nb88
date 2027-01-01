// Disco FAT12 de 1 MB. Na RAM ficam so o boot, a FAT, a raiz e os setores que o computador gravar;
// o conteudo dos arquivos e gerado na hora da leitura.
// Depois de o computador gravar nele, nada do conteudo e confiavel: tudo e conferido.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "disco.h"

void virt_medir(virt_t *v) {
    v->ci = 0; v->co = 0;
    if (v->fixo) { v->tam = strlen(v->fixo); return; }
    char s[LINHA_MAX];
    v->tam = 0;
    for (int i = 0; i < v->linhas; i++) {
        v->linha(i, s, sizeof s);
        v->tam += strlen(s);
    }
}
size_t virt_ler(virt_t *v, size_t de, void *b, size_t n) {
    if (de >= v->tam) return 0;
    if (n > v->tam - de) n = v->tam - de;
    if (v->fixo) { memcpy(b, v->fixo + de, n); return n; }
    if (de < v->co) { v->ci = 0; v->co = 0; }
    char s[LINHA_MAX];
    size_t feito = 0;
    while (feito < n && v->ci < v->linhas) {
        v->linha(v->ci, s, sizeof s);
        size_t t = strlen(s);
        if (de + feito < v->co + t) {
            size_t dentro = de + feito - v->co, q = t - dentro < n - feito ? t - dentro : n - feito;
            memcpy((char *)b + feito, s + dentro, q);
            feito += q;
            if (dentro + q < t) break; // a linha continua na proxima leitura
        }
        v->co += t; v->ci++;
    }
    return feito;
}

#define FATS 6
#define RAIZ (1 + FATS)
#define ENTRADAS 64
#define DADOS (RAIZ + 4)
#define GRUPOS (SETORES - DADOS)
#define GRAVADOS 160 // setores de dados que o computador pode reescrever (alocados so quando gravados)
typedef struct { uint8_t meta[DADOS * SETOR]; uint8_t *g[GRAVADOS]; uint16_t glba[GRAVADOS]; int ng, perdas;
                 arquivo_t arq[8]; uint16_t ini[8], usa[8]; int n; } disco_t;
static disco_t *d;

static void p16(uint8_t *p, int v) { p[0] = v; p[1] = v >> 8; }
static void fat_por(uint8_t *f, int c, int v) {
    uint8_t *p = f + c * 3 / 2;
    if (c & 1) { p[0] = (p[0] & 0x0F) | (v << 4); p[1] = v >> 4; }
    else { p[0] = v; p[1] = (p[1] & 0xF0) | ((v >> 8) & 0x0F); }
}
static int fat_ver(const uint8_t *f, int c) {
    const uint8_t *p = f + c * 3 / 2;
    return c & 1 ? p[0] >> 4 | p[1] << 4 : p[0] | (p[1] & 0x0F) << 8;
}
void disco_soltar(void) {
    if (d) for (int i = 0; i < d->ng; i++) free(d->g[i]);
    free(d); d = NULL;
}
int disco_perdas(void) { return d ? d->perdas : 0; }
int disco_montar(const arquivo_t *arq, int n) {
    disco_soltar();
    if (!(d = calloc(1, sizeof *d))) return 0;
    uint8_t *b = d->meta, *fat = b + SETOR, *raiz = b + RAIZ * SETOR;
    memcpy(b, "\xEB\x3C\x90MSDOS5.0", 11);
    p16(b + 11, SETOR); b[13] = 1; p16(b + 14, 1); b[16] = 1; p16(b + 17, ENTRADAS);
    p16(b + 19, SETORES); b[21] = 0xF8; p16(b + 22, FATS); p16(b + 24, 1); p16(b + 26, 1);
    b[36] = 0x80; b[38] = 0x29; memcpy(b + 43, "GPS NB88   FAT12   ", 19);
    b[510] = 0x55; b[511] = 0xAA;
    fat_por(fat, 0, 0xFF8); fat_por(fat, 1, 0xFFF);
    memcpy(raiz, "GPS NB88   ", 11); raiz[11] = 0x08;
    int cl = 2;
    for (int i = 0; i < n && i < 8; i++) {
        size_t tam = arq[i].v->tam;
        int usa = (tam + SETOR - 1) / SETOR;
        if (cl - 2 + usa > GRUPOS) break;
        uint8_t *e = raiz + 32 * (i + 1);
        memcpy(e, arq[i].nome, 11); e[11] = 0x20;
        p16(e + 24, 0x5D9F); p16(e + 26, usa ? cl : 0); p16(e + 28, tam); p16(e + 30, tam >> 16);
        d->arq[i] = arq[i]; d->ini[i] = cl; d->usa[i] = usa; d->n = i + 1;
        for (int k = 0; k < usa; k++, cl++) fat_por(fat, cl, k == usa - 1 ? 0xFFF : cl + 1);
    }
    return 1;
}
void disco_ler_setor(uint32_t lba, uint8_t *b) {
    memset(b, 0, SETOR);
    if (!d || lba >= SETORES) return;
    if (lba < DADOS) { memcpy(b, d->meta + lba * SETOR, SETOR); return; }
    for (int i = 0; i < d->ng; i++)
        if (d->glba[i] == lba) { memcpy(b, d->g[i], SETOR); return; }
    int cl = lba - DADOS + 2;
    for (int i = 0; i < d->n; i++)
        if (cl >= d->ini[i] && cl < d->ini[i] + d->usa[i]) { virt_ler(d->arq[i].v, (size_t)(cl - d->ini[i]) * SETOR, b, SETOR); return; }
}
void disco_gravar_setor(uint32_t lba, const uint8_t *b) {
    if (!d || lba >= SETORES) return;
    if (lba < DADOS) { memcpy(d->meta + lba * SETOR, b, SETOR); return; }
    int i = 0;
    while (i < d->ng && d->glba[i] != lba) i++;
    if (i == d->ng) { // setor novo: pede memoria; sem ela (ou cheio) reaproveita o mais antigo
        uint8_t *novo = d->ng < GRAVADOS ? malloc(SETOR) : NULL;
        if (!novo) {
            d->perdas++;
            if (!d->ng) return;
            novo = d->g[0];
            memmove(d->g, d->g + 1, (d->ng - 1) * sizeof d->g[0]);
            memmove(d->glba, d->glba + 1, (d->ng - 1) * sizeof d->glba[0]);
            i = --d->ng;
        }
        d->g[i] = novo; d->glba[i] = lba; d->ng++;
    }
    memcpy(d->g[i], b, SETOR);
}
int disco_ler(const char *nome, char *saida, int max) {
    if (max < 1 || !d) return -1;
    saida[0] = 0;
    for (int i = 0; i < ENTRADAS; i++) {
        const uint8_t *e = d->meta + RAIZ * SETOR + 32 * i;
        if (!e[0]) break;
        if (e[0] == 0xE5 || (e[11] & 0x18) || memcmp(e, nome, 11)) continue;
        uint32_t tam = e[28] | e[29] << 8 | (uint32_t)e[30] << 16 | (uint32_t)e[31] << 24;
        if (tam > (uint32_t)(max - 1)) tam = max - 1;
        int cl = e[26] | e[27] << 8;
        uint32_t lido = 0;
        uint8_t setor[SETOR];
        for (int passos = 0; lido < tam && passos < GRUPOS; passos++) { // limita ate FAT em circulo
            if (cl < 2 || cl >= GRUPOS + 2) break;
            uint32_t q = tam - lido > SETOR ? SETOR : tam - lido;
            disco_ler_setor(DADOS + cl - 2, setor);
            memcpy(saida + lido, setor, q);
            lido += q;
            cl = fat_ver(d->meta + SETOR, cl);
        }
        saida[lido] = 0;
        return lido;
    }
    return -1;
}
int lista_ler(const char *t, char lista[MAXI][TAMI]) {
    int n = 0;
    if (!strncmp(t, "\xFF\xFE", 2) || !strncmp(t, "\xFE\xFF", 2)) return 0; // UTF-16
    if (!strncmp(t, "\xEF\xBB\xBF", 3)) t += 3; // marca do Bloco de Notas
    while (*t && n < MAXI) {
        char nome[TAMI]; int k = 0, colunas = 0;
        while (*t == ' ' || *t == '\t') t++;
        int comentario = *t == '#';
        for (; *t && *t != '\n' && *t != '\r'; t++) {
            unsigned char c = *t;
            if (comentario || colunas >= 18 || k >= TAMI - 1) continue;
            if (c == 0xC3 && (unsigned char)t[1] >= 0x80 && (unsigned char)t[1] <= 0xBF) {
                if (k + 2 > TAMI - 1) continue;
                nome[k++] = c; nome[k++] = *++t; colunas++;
            } else if (c >= 0xC0 && !((unsigned char)t[1] >= 0x80 && (unsigned char)t[1] <= 0xBF)) {
                if (k + 2 <= TAMI - 1) { nome[k++] = 0xC3; nome[k++] = c - 0x40; colunas++; } // Latin-1
            } else if (c >= 32 && c < 127 && !strchr(";<>&\"", c)) { // nao quebra o CSV nem o KML
                nome[k++] = c >= 'a' && c <= 'z' ? c - 32 : c; colunas++;
            }
        }
        while (k && nome[k - 1] == ' ') k--;
        nome[k] = 0;
        if (k) memcpy(lista[n++], nome, k + 1);
        while (*t == '\n' || *t == '\r') t++;
    }
    return n;
}
