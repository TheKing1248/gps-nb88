# Manual de hardware: LandMeter ZL190 Plus (placa NB-88_MB V2.2)

Levantado por inspecao da placa e desmontagem do firmware original (projeto `CM84_english`,
ESP-IDF 4.4.4). **Itens marcados (?) ainda nao foram confirmados na placa.**

## Componentes
| Peca | Funcao |
|---|---|
| ESP32-S3 (QFN56, rev 0.2), cristal 40 MHz | processador |
| Winbond 25Q128 (16 MB) | flash |
| TD1050 | receptor GNSS |
| AW9523B | expansor I2C (teclas, liga/desliga, amplificador) |
| NS4890C | amplificador de audio |
| Tela 240x320 ST7789 (identificado pelos comandos) | SPI |
| LiPo 3,7 V 4000 mAh, USB-C | energia (o USB nao enumera no computador no modo normal) |

Sem Secure Boot e sem criptografia da flash.

## Pinos
| Funcao | Pino |
|---|---|
| Tela MOSI / SCLK / CS | GPIO 6 / 5 / 3 (SPI2, 40 MHz, modo 0) |
| Tela DC / RESET | GPIO 4 / 8 |
| Brilho (PWM, 330 Hz, 13 bits) | GPIO 15 |
| GPS: ESP recebe / transmite | GPIO 18 / 17 (UART2, 115200 8N1) |
| I2C SDA / SCL (AW9523B, endereco 0x58, 400 kHz) | GPIO 13 / 14 |
| AW9523B reset | GPIO 21 |
| Audio PWM | GPIO 9 |
| Bateria (ADC1 canal 1) | GPIO 2 (fator de conversao ?) |
| GPIO 0 (boot); nao e o botao de ligar | GPIO 0 |
| Entradas sem funcao conhecida (?) | GPIO 11, 12, 16 |
| Saidas sem funcao conhecida (?) | GPIO 10, 38; GPIO 46 = LED ultravioleta (PWM; "uvLed" no original, confirmado). LED branco: tem circuito proprio (2 transistores perto do cabo da NB-88_LED), pino ainda nao achado |

## AW9523B
| Pino | Funcao |
|---|---|
| P0_0..P0_3 | linhas do teclado (entradas, 0 = apertada) |
| P1_0..P1_2 | colunas do teclado (saidas, coluna ativa em 0) |
| P0_5 | **botao de ligar** (1 = apertado), confirmado na placa |
| P1_4 | **mantem o aparelho ligado** (1 = ligado, 0 = desliga) |
| P1_7 | liga o amplificador (confirmado: faz barulho no alto-falante) |

## Tela: inicializacao usada pelo original
RESET baixo/alto; `36:80` (nesta placa usamos `36:00`; com 80 a imagem sai invertida no nosso codigo) `3A:55` `B2:0C0C003333` `B7:45` `BB:2B` `C0:2C` `C2:01FF` `C3:11`
`C4:20` `C6:0F` `D0:A4` `E0:D000050E150D3743470915121619` `E1:D000050D0C062D44400E1C181619` `11` `29`.

## Particoes originais
nvs 0x9000, phy_init 0xF000, factory 0x10000 (1 MB), audio 0x110000 (184 KB),
para 0x13E000, user 0x13F000, storage 0x62E000 (FAT).

## Gravacao pela serial
1. Furos no verso: `RX0 TX0 GND`, ligados a um adaptador de **3,3 V** (usamos um Raspberry Pi 4:
   GND pino 6, TX0 do GPS no pino 10, RX0 do GPS no pino 8). Nunca ligar 5 V.
2. Modo de gravacao: unir o GPIO0 ao GND (ha um footprint vazio para isso) ao ligar; soltar apos 3 s.
3. **Antes de tudo, copiar a flash inteira** (16 MB), em uma unica conexao:
   `esptool --port /dev/serial0 --before no-reset --after no-reset --baud 230400 read-flash 0 0x1000000 original.bin`
4. Para voltar ao original: `esptool ... write-flash 0 original.bin`

## Bateria
Polimero de litio, 3,7 V, 4000 mAh (14,8 Wh). Leitura no GPIO 2 (ADC1 canal 1); o divisor ainda nao foi conferido.
