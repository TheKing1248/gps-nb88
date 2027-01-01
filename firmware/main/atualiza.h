#pragma once
#include "disco.h"
// atualizacao sem fio: o aparelho vira um ponto de acesso Wi-Fi com uma pagina para enviar o nb88.bin
const char *atualiza_iniciar(char senha[20], const char *versao, virt_t *const arq[4]); // pontos, areas, mapa, diagnostico // NULL se deu certo, senao o motivo
int atualiza_conectado(void);                // 1 se um celular ou computador entrou na rede
int atualiza_progresso(void);                // -1 parado, 0..99 recebendo, 100 gravado
const char *atualiza_erro(void);             // ultimo erro de envio, ou NULL
// entra na rede cadastrada e instala a versao do GitHub, se for mais nova; NULL = instalada (reiniciar)
const char *internet_atualizar(const char *versao, int (*passo)(const char *fase, int pct)); // passo devolve 1 para cancelar
int cabo_tratar(void); // atualizacao pela porta serial USB; 1 = gravou, reiniciar
void cabo_cancelar(void); // ao sair do modo USB: larga um envio pela metade
// o que a tela mostra durante a atualizacao pela internet
typedef struct { char rede[33], ip[16], nova[32]; int sinal, lido_kb, total_kb, motivo, quedas; } internet_t;
const internet_t *internet_info(void);
int atualiza_diag_baixado(void);             // 1 depois que o arquivo de diagnostico foi pedido
// lista no formato do sha256sum ("soma  nome") dos arquivos gerados; ate 4
const char *somar(const char *const *nomes, virt_t *const *arq, int n);
void atualiza_parar(void); // desliga o Wi-Fi (ponto de acesso ou rede) e deixa pronto para ligar de novo
