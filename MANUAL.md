# Manual rápido: GPS LandMeter ZL190 Plus (firmware 5.6)

## Botões

| Botão | O que faz |
|---|---|
| Ligar | Segurar para ligar ou desligar |
| Alfinete | Menu MEDIR |
| Folhinha | Meus dados (pontos, áreas, memória) |
| Engrenagem | MENU geral |
| Lupa + e - | Brilho. No zero a luz apaga e o aparelho continua funcionando |
| Voltar | Volta para a tela anterior |
| Esquerda + Direita por 3 s | Modo de gravação pelo fio |

## Menu MEDIR (alfinete)

- **Marcar ponto:** escolha o nome e aperte OK. Volta à lista para o próximo. Direita começa uma figura nova. Voltar sai.
- **Mapa dos pontos:** setas rolam, lupa dá zoom, alfinete vai ao próximo ponto, folhinha liga/desliga as linhas.
  OK edita o ponto do centro: trocar nome, trazer para onde você está ou apagar.
- **Medir andando:** OK pausa e continua. Baixo zera. Voltar termina.
- **Medir por cantos:** OK marca cada canto. Baixo zera. Voltar termina.
- **Ir até um ponto** e **Minha posição**.

Ao terminar uma medição: **OK salva**, **Direita apaga**, **Voltar continua medindo**.

## MENU (engrenagem)

Meus dados, Modo USB, Cobrinha, Ajustes, Diagnóstico, Sobre, Lanterna, Wi-Fi, Baixar da internet, Desligar.

## Ajustes

Brilho, formato das coordenadas, fuso, refazer teclas, bateria (porcento, milivolt ou oculta), tema, cor, sobre,
ponto a cada (metros), verificar memória, som, testar som, apaga tela (tempo), senha do Wi-Fi,
proteção térmica, calibrar bateria, depois do tempo (só a luz ou desligar o LCD).

## Atualizar pelo Wi-Fi

1. MENU > WI-FI.
2. No celular, entre na rede **LandMeter-GPS** com a senha que aparece na tela.
3. Abra **192.168.4.1**, escolha o arquivo `.bin` e envie.
4. Quando a tela voltar, **aperte uma tecla**. Sem isso, a versão anterior volta.

Na mesma página dá para baixar pontos, áreas e o mapa (KML), e trocar a senha.

## Atualizar direto do GitHub

1. Uma vez só: MENU > WI-FI, abra 192.168.4.1 e salve o nome e a senha da sua rede (2,4 GHz).
2. MENU > BAIXAR DA INTERNET. Ele só instala se a versão for mais nova. Voltar cancela.
3. Quando a tela voltar, aperte uma tecla.

Nos dois caminhos o GPS confere o SHA-256 e a assinatura antes de instalar; arquivo corrompido é recusado.
A senha da rede fica guardada no aparelho sem criptografia.

## Atualizar pelo computador (aplicativo)

No Mac, dois cliques em `atualizador/Atualizar GPS.command` (no Windows, `Atualizar GPS.bat`; precisa do Python 3).
A página que abre baixa a versão do GitHub (ou aceita um arquivo) e envia pelo **Wi-Fi** do GPS ou pelo **cabo USB**.

- **Cabo:** no GPS, MENU > MODO USB, ligue o cabo e clique em "Enviar pelo cabo". No Windows: `py -m pip install pyserial`.
- O cabo precisa do firmware 5.6 ou mais novo e **ainda não foi testado no aparelho**.

## Bateria

- No cabo e desligado aparece a bateria. Um toque em Ligar mostra a porcentagem; segurar liga.
- **Calibrar:** carregue até encher, tire do cabo, Ajustes > Calibrar bateria > OK.

## Editar a lista de nomes

MENU > Modo USB. Edite `LISTA.TXT` no computador (um nome por linha, até 30), salve, ejete e aperte Voltar.

## Ainda não testado no aparelho

A versão 5.6 foi compilada e revisada, mas não testada. O modo USB nunca foi testado no aparelho.
