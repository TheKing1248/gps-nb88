// pontos e areas salvos, e os arquivos gerados a partir deles (sem montar o arquivo inteiro na RAM)
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "disco.h"

#define MAXP 2000   // pontos: o limite e a RAM do aparelho
#define MAXA 1000   // areas
#define MAXN 64     // nomes diferentes em uso ao mesmo tempo

typedef struct { double lat, lon; } pos_t;
typedef struct { float m2, per; uint16_t n, ano; uint8_t modo, d, mes, h, min; } area_t;
typedef struct {
    int n;
    pos_t p[MAXP];
    uint8_t nome[MAXP];   // posicao em nomes[]
    uint8_t figura[MAXP]; // 1: o ponto comeca uma figura nova no mapa
    char nomes[MAXN][TAMI];
} pontos_t;
typedef struct { int n; area_t a[MAXA]; } areas_t;
extern pontos_t pontos;
extern areas_t areas;

const char *nome_de(int i);
int nome_por(int i, const char *nome); // 0 se ja ha MAXN nomes diferentes
void ponto_tirar(int i);

// memoria permanente (fornecida por quem usa): 0 se deu certo
int flash_ler(size_t onde, void *b, size_t n);
int flash_apagar(size_t onde, size_t n); // multiplos de 4096
int flash_gravar(size_t onde, const void *b, size_t n);
#define DADOS_AREA (2 * 0x40000) // duas copias: a nova so vale depois de gravada inteira
int dados_carregar(void); // 1 se achou dados gravados
int dados_salvar(void);   // 1 se gravou
int dados_zerar(void);    // 1 se apagou as duas copias

extern virt_t v_pontos, v_areas, v_kml;
void arquivos_preparar(void); // recalcula os tamanhos depois que os dados mudam
