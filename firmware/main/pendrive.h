#pragma once
#include "disco.h"
// vira um pen drive (disco deve ter DISCO bytes, ja montado) ate sair() devolver 1
// ou o computador ejetar; devolve 0 se nao conseguiu iniciar
int pendrive(uint8_t *disco, int (*sair)(int conectado));
