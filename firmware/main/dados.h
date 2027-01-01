// pontos e areas salvos, e os arquivos gerados a partir deles (sem montar o arquivo inteiro na RAM)
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "disco.h"

#define MAXP 2000   // pontos: o limite e a RAM do aparelho
#define MAXA 1000   // areas
#define MAXN 64     // nomes diferentes em uso ao mesmo tempo
#define MAXV 2000   // cantos guardados para o desenho, somando todas as medidas
#define MAXVA 40    // cantos guardados por medida; as maiores ficam com o desenho resumido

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
typedef struct { int32_t lat, lon; } vert_t; // em 1e-7 grau (1 cm)
typedef struct { int n; uint8_t nv[MAXA]; vert_t v[MAXV]; } formas_t; // nv[i]: cantos da medida i, em sequencia em v[]
extern pontos_t pontos;
extern areas_t areas;
extern formas_t formas;

// desenho das medidas: sempre na mesma ordem de areas.a[]
int forma_inicio(int i);                      // onde comecam em formas.v os cantos da medida i
pos_t forma_pos(int k);                       // canto k de formas.v
void forma_por(int i, const pos_t *v, int n); // guarda o desenho da medida nova i (a ultima); sem espaco, fica sem desenho
void forma_tirar(int i);                      // ao apagar a medida i (antes de tira-la de areas.a)
void forma_canto_mudar(int k, pos_t p);
void forma_canto_tirar(int i, int k);         // tira o canto k (posicao em formas.v) da medida i
void forma_canto_repor(int i, int k, vert_t v);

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
