# Custom Firmware LandMeter ZL190 Plus

Firmware alternativo para o GPS de mao LandMeter ZL190 Plus (placa NB-88_MB V2.2).

Firmware em portugues, escrito do zero em ESP-IDF, para o ESP32-S3 deste aparelho.
Editado por Athos Borges.

**Experimental:** parte das funcoes ainda nao foi confirmada no aparelho. Use por sua conta e risco.

## Funcoes
- Posicao (latitude, longitude, altitude), precisao, data, hora e satelites por sistema.
- Area andando ou por cantos (ha, alqueire goiano, m2, perimetro), com desenho na tela.
- Pontos com nome, mapa com figuras separadas e navegacao ate um ponto.
- Atualizacao assinada e download dos dados pelo Wi-Fi do proprio aparelho.
- Aplicativo para atualizar pelo computador (pasta `atualizador`), por Wi-Fi ou cabo USB.
- Modo USB (pendrive), carga e calibracao da bateria, protecao termica, cobrinha.

Como usar: [MANUAL.md](MANUAL.md). Hardware: [HARDWARE.md](HARDWARE.md). Testes: [TESTES.md](TESTES.md).

## Compilar
As atualizacoes sao assinadas. Crie a sua propria chave (nunca publique a chave privada):

    cd firmware
    mkdir -p ../keys
    espsecure.py generate_signing_key --version 2 --scheme rsa3072 ../keys/chave_privada.pem
    idf.py set-target esp32s3
    idf.py build          # testado com ESP-IDF 5.5.7

Um aparelho so aceita atualizacao pelo Wi-Fi assinada com a mesma chave do firmware que ele ja tem.
Na primeira vez, grave pelo fio.

## Gravar
**Antes de tudo, faca a copia dos 16 MB originais do seu aparelho**; o firmware original nao e
distribuido aqui. Veja o [manual do hardware](HARDWARE.md).
