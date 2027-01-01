# Pinos do ESP32-S3 no NB-88
Lidos do firmware original (desmontagem). Ainda nao testados na placa.

| Funcao | GPIO | Origem |
|---|---|---|
| GPS: UART2, ESP transmite | 17 | uart_set_pin |
| GPS: UART2, ESP recebe | 18 | uart_set_pin, 115200 8N1 |
| Tela SPI2: MOSI | 6 | spi_bus_initialize |
| Tela SPI2: SCLK | 5 | spi_bus_initialize |
| Tela SPI2: CS | 3 | spi_bus_add_device, 40 MHz, modo 0 |
| I2C: SDA | 13 | i2c_config, 400 kHz |
| I2C: SCL | 14 | i2c_config |
| Tecla (entrada) | 0 | gpio_config bk_gpio_config |

## Falta descobrir
Tela DC e reset, brilho (PWM), som (I2S ou PWM), canais ADC da bateria e teclas,
saidas do AW9523B, modelo do controlador da tela.
