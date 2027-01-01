#pragma once
#include "disco.h"
// vira um pen drive (com o disco ja montado) ate sair() devolver 1
// ou o computador ejetar; devolve 0 se nao conseguiu iniciar
int pendrive(int (*sair)(int conectado));
