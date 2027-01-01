#pragma once
#include <stddef.h>
#include <stdint.h>
// arquivo lido aos pedacos: um texto pronto (fixo) ou gerado linha a linha
typedef struct {
    const char *fixo;
    int (*linha)(int i, char *s, size_t max);
    int linhas;
    size_t tam;
    int ci; size_t co; // onde a ultima leitura parou
} virt_t;
#define LINHA_MAX 192
void virt_medir(virt_t *v);
size_t virt_ler(virt_t *v, size_t de, void *b, size_t n); // devolve quantos bytes copiou

#define SETOR 512
#define SETORES 2048 // disco de 1 MB
#define MAXI 30      // nomes na lista
#define TAMI 25      // bytes por nome (acentos usam 2), com o zero do fim
typedef struct { const char *nome; virt_t *v; } arquivo_t; // nome no formato 8.3: "PONTOS  CSV"
int disco_montar(const arquivo_t *arq, int n); // 0 se faltou memoria
void disco_soltar(void);
int disco_perdas(void); // setores gravados pelo computador que nao couberam
void disco_ler_setor(uint32_t lba, uint8_t *b);
void disco_gravar_setor(uint32_t lba, const uint8_t *b);
// copia o arquivo para saida (sempre termina em zero); devolve o tamanho ou -1
int disco_ler(const char *nome, char *saida, int max);
// uma linha por nome; linhas vazias e iniciadas por # sao ignoradas
int lista_ler(const char *texto, char lista[MAXI][TAMI]);
