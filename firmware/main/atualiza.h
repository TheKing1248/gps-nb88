#pragma once
// atualizacao sem fio: o aparelho vira um ponto de acesso Wi-Fi com uma pagina para enviar o nb88.bin
const char *atualiza_iniciar(char senha[20], const char *versao, const char *pontos, const char *areas, const char *kml); // NULL se deu certo, senao o motivo
int atualiza_conectado(void);                // 1 se um celular ou computador entrou na rede
int atualiza_progresso(void);                // -1 parado, 0..99 recebendo, 100 gravado
const char *atualiza_erro(void);             // ultimo erro de envio, ou NULL
// entra na rede cadastrada e instala a versao do GitHub, se for mais nova; NULL = instalada (reiniciar)
const char *internet_atualizar(const char *versao, int (*passo)(const char *fase, int pct)); // passo devolve 1 para cancelar
int cabo_tratar(void); // atualizacao pela porta serial USB; 1 = gravou, reiniciar
