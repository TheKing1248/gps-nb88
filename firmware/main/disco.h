#pragma once
#include <stdint.h>
typedef struct { const char *nome, *texto; } arquivo_t; // nome no formato 8.3: "PONTOS  CSV"
#define SETOR 512
#define SETORES 128
#define DISCO (SETOR * SETORES)
#define MAXI 30  // nomes na lista
#define TAMI 25  // bytes por nome (acentos usam 2), com o zero do fim
void disco_montar(uint8_t *disco, const arquivo_t *arq, int n);
// copia o arquivo para saida (sempre termina em zero); devolve o tamanho ou -1
int disco_ler(const uint8_t *disco, const char *nome, char *saida, int max);
// uma linha por nome; linhas vazias e iniciadas por # sao ignoradas
int lista_ler(const char *texto, char lista[MAXI][TAMI]);
