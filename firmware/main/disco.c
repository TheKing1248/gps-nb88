// Disco FAT12 de 64 KB na RAM. Setor 0 boot, 1 FAT, 2-5 raiz (64 entradas), 6.. dados.
// Depois de o computador gravar nele, nada do conteudo e confiavel: tudo e conferido.
#include <string.h>
#include "disco.h"
#define RAIZ 2
#define ENTRADAS 64
#define DADOS 6
#define GRUPOS (SETORES - DADOS)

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
void disco_montar(uint8_t *disco, const arquivo_t *arq, int n) {
    memset(disco, 0, DISCO);
    uint8_t *b = disco, *fat = disco + SETOR, *raiz = disco + RAIZ * SETOR;
    memcpy(b, "\xEB\x3C\x90MSDOS5.0", 11);
    p16(b + 11, SETOR); b[13] = 1; p16(b + 14, 1); b[16] = 1; p16(b + 17, ENTRADAS);
    p16(b + 19, SETORES); b[21] = 0xF8; p16(b + 22, 1); p16(b + 24, 1); p16(b + 26, 1);
    b[36] = 0x80; b[38] = 0x29; memcpy(b + 43, "GPS NB88   FAT12   ", 19);
    b[510] = 0x55; b[511] = 0xAA;
    fat_por(fat, 0, 0xFF8); fat_por(fat, 1, 0xFFF);
    memcpy(raiz, "GPS NB88   ", 11); raiz[11] = 0x08;
    int cl = 2;
    for (int i = 0; i < n && i < ENTRADAS - 1; i++) {
        size_t tam = strlen(arq[i].texto);
        int usa = (tam + SETOR - 1) / SETOR;
        if (tam > GRUPOS * SETOR || cl - 2 + usa > GRUPOS) break;
        uint8_t *e = raiz + 32 * (i + 1);
        memcpy(e, arq[i].nome, 11); e[11] = 0x20;
        p16(e + 24, 0x5D9F); p16(e + 26, usa ? cl : 0); p16(e + 28, tam);
        memcpy(disco + (DADOS + cl - 2) * SETOR, arq[i].texto, tam);
        for (int k = 0; k < usa; k++, cl++) fat_por(fat, cl, k == usa - 1 ? 0xFFF : cl + 1);
    }
}
int disco_ler(const uint8_t *disco, const char *nome, char *saida, int max) {
    if (max < 1) return -1;
    saida[0] = 0;
    for (int i = 0; i < ENTRADAS; i++) {
        const uint8_t *e = disco + RAIZ * SETOR + 32 * i;
        if (!e[0]) break;
        if (e[0] == 0xE5 || (e[11] & 0x18) || memcmp(e, nome, 11)) continue;
        uint32_t tam = e[28] | e[29] << 8 | (uint32_t)e[30] << 16 | (uint32_t)e[31] << 24;
        if (tam > (uint32_t)(max - 1)) tam = max - 1;
        int cl = e[26] | e[27] << 8;
        uint32_t lido = 0;
        for (int passos = 0; lido < tam && passos < GRUPOS; passos++) { // limita ate FAT em circulo
            if (cl < 2 || cl >= GRUPOS + 2) break;
            uint32_t q = tam - lido > SETOR ? SETOR : tam - lido;
            memcpy(saida + lido, disco + (DADOS + cl - 2) * SETOR, q);
            lido += q;
            cl = fat_ver(disco + SETOR, cl);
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
