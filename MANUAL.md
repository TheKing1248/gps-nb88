# Manual rápido: GPS LandMeter ZL190 Plus (firmware 5.27)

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
- **Área andando:** OK pausa e continua. Baixo zera. Voltar termina.
- **Área por cantos:** OK marca cada canto. Baixo zera. Voltar termina.
- **Ir até um ponto** e **Minha posição**.

Ao terminar uma medição: **OK salva**, **Direita apaga**, **Voltar continua medindo**.

Ao ligar e ao desligar aparece a tela de abertura, com bateria, pontos, áreas e total medido. As duas duram 5 segundos e têm uma barrinha de progresso; uma tecla pula a abertura.

## MENU (engrenagem)

| Grupo | O que tem |
|---|---|
| Meus dados | Pontos, áreas andando, áreas por cantos, memória |
| Conexões | Wi-Fi pelo celular, Baixar da internet, Modo USB |
| Ajustes | Tela, GPS e medidas, Som, Energia, Sistema |
| Aparelho | Sobre o aparelho, Diagnóstico, Verificar memória, Restaurar, Enviar diagnóstico |
| Extras | Lanterna (luz branca ou ultravioleta; Esquerda/Direita troca), Calendário (com as luas marcadas), Sol e lua, Cobrinha |
| Desligar | |

## Ajustes

- **Tela:** brilho, tema, cor, apaga tela, depois do tempo.
- **GPS e medidas:** formato das coordenadas, fuso, ponto a cada (metros).
- **Som:** ligar e testar.
- **Energia:** como mostrar a bateria, calibrar, proteção térmica.
- **Sistema:** refazer teclas, senha do Wi-Fi.

No Wi-Fi e no Baixar da internet, **Voltar** volta ao menu sem reiniciar.

## Restauração

MENU > Aparelho > Restaurar, ou **ligar segurando Baixo**.

- **Reiniciar:** não apaga nada.
- **Ajustes de fábrica:** mantém pontos e áreas.
- **Apagar tudo:** pontos, áreas, ajustes, senha e rede. Pede duas confirmações.
- **Versão de fábrica:** volta à versão antiga gravada pelo fio.

Teclas e calibração da bateria nunca são apagadas.

## Menu MEDIR (botão do alfinete)

| Item | O que faz |
|---|---|
| Marcar ponto | Salva a posição com um nome |
| Mapa dos pontos | Mostra os pontos e as figuras |
| Área andando | Mede a área dando a volta no terreno |
| Área por cantos | Mede a área marcando os cantos |
| Distância andando | Mede só o comprimento andado; fica salvo em Meus dados > Distâncias |
| Altura e declive | Diferença de altura, inclinação (% e graus) e comprimento na rampa a partir de um ponto de partida |
| Navegar | Ir até um ponto, Bússola, Minha posição e Satélites |

**Satélites:** mostra quantos estão à vista e em uso por sistema, o céu visto de cima e, apertando OK, cada satélite com o sinal.
**Barrinhas de sinal:** no alto da tela, de 0 a 5. Para medir, o ideal é 3 ou mais.
**Preço por hectare:** em Ajustes > GPS e medidas. Com um preço definido, as telas de área mostram o valor em reais.
**Altura e declive** usa a altitude do GPS, que erra alguns metros: só serve em trechos longos ou bem inclinados.

## Bússola e seta

O aparelho não tem bússola magnética. O rumo vem do GPS e **só funciona andando** (acima de uns 2 km/h).
- **Medir > Bússola:** o alto da tela é para onde você anda; o N vermelho mostra o norte.
- **Ir até um ponto:** a seta amarela mostra para que lado virar. Parado, aparece "ANDE".

## Quantos pontos e áreas

Até **2000 pontos** e **1000 áreas** (o que a memória do aparelho comporta). Quando encher, aparece
**CHEIO! APAGUE ALGO**. Na primeira vez, a 5.14 copia os pontos e áreas que já existiam. Se voltar para
uma versão antiga, ela mostra só o que havia antes da atualização.

**Área andando:** antes de começar, escolha de quantos em quantos metros gravar (1 a 200). A tela mostra quantos
quilômetros cabem. Se a memória da caminhada encher, o GPS salva a área sozinho, avisa e encerra a medição.
Fica salvo o resultado (área e perímetro), não o desenho do trajeto.

## Segurança da página do Wi-Fi

A página só responde pelo endereço `192.168.4.1`, e os envios só são aceitos vindos dela ou do aplicativo.
Por isso, a partir da 5.15, use o aplicativo do computador da mesma versão (está no mesmo lançamento do GitHub).

## Conferência dos arquivos

- **Atualização:** o GPS confere SHA-256 e assinatura antes de instalar.
- **Arquivos gerados:** o `sha256.txt` (página do Wi-Fi e Modo USB) traz o código de cada um.
  O aplicativo baixa e confere sozinho. No Mac, à mão: `shasum -a 256 -c sha256.txt`.

## Atualizar pelo Wi-Fi

1. MENU > Conexões > Wi-Fi.
2. No celular, entre na rede **LandMeter-GPS** com a senha que aparece na tela.
3. Abra **192.168.4.1**, escolha o arquivo `.bin` e envie.
4. Quando a tela voltar, **aperte uma tecla**. Sem isso, a versão anterior volta.

Na mesma página dá para baixar pontos, áreas e o mapa (KML), e trocar a senha.

## Atualizar direto do GitHub

1. Uma vez só: MENU > Conexões > Wi-Fi, abra 192.168.4.1 e salve o nome e a senha da sua rede (2,4 GHz).
2. MENU > Conexões > Baixar da internet. A tela mostra a rede, o IP, o sinal, cada passo e o quanto já baixou.
   Só instala se a versão for mais nova. Voltar cancela.
3. Quando a tela voltar, aperte uma tecla.

Nos dois caminhos o GPS confere o SHA-256 e a assinatura antes de instalar; arquivo corrompido é recusado.
A senha da rede fica guardada no aparelho sem criptografia.

## Atualizar pelo computador (aplicativo)

No Mac, dois cliques em `atualizador/Atualizar GPS.command` (no Windows, `Atualizar GPS.bat`; precisa do Python 3).
A página que abre baixa a versão do GitHub (ou aceita um arquivo) e envia pelo **Wi-Fi** do GPS ou pelo **cabo USB**.

- **Cabo:** no GPS, MENU > Conexões > Modo USB, ligue o cabo e clique em "Enviar pelo cabo". No Windows: `py -m pip install pyserial`.
- O cabo precisa do firmware 5.17 ou mais novo e **ainda não foi testado no aparelho**.

## Diagnóstico (para pedir melhorias)

**Enviar pelo Wi-Fi:** MENU > Aparelho > Enviar diagnóstico, conecte o celular na rede do GPS, abra 192.168.4.1,
toque em **Baixar diagnóstico** e compartilhe o arquivo.
O arquivo usa um espaço fixo de memória, que não cresce. Só o histórico da tela Diagnóstico fica gravado
(até 1,6 KB); o botão **Apagar histórico salvo no GPS** remove. Não há envio por Bluetooth.

- Quando notar um problema, abra MENU > Aparelho > **Diagnóstico** e aperte **OK**: fica um registro daquele momento.
- Pegue o arquivo pela página do Wi-Fi ("Diagnóstico do aparelho"), pelo aplicativo, ou como `DIAG.TXT` no Modo USB.
- Ele não leva coordenadas nem senhas.

## Bateria

- No cabo e desligado aparece a bateria. Um toque em Ligar mostra a porcentagem; segurar liga.
- **Calibrar:** carregue até encher, tire do cabo, Ajustes > Energia > Calibrar bateria > OK.

## Editar a lista de nomes

MENU > Conexões > Modo USB. Edite `LISTA.TXT` no computador (um nome por linha, até 30), salve, ejete e aperte Voltar.

## Ainda não testado no aparelho

A versão 5.17 foi compilada e revisada, mas não testada. O modo USB nunca foi testado no aparelho.

## Desenho das medidas salvas (5.22)

Em Meus dados, abra uma área ou distância e aperte **OK** para ver o desenho. Setas rolam, lupa dá zoom.
Nas **áreas por cantos**, o alfinete passa de canto em canto e OK edita o canto marcado: trazer para a posição
atual do GPS ou apagar (mínimo de 3 cantos). A área e o perímetro são refeitos e gravados.
O desenho guarda até 40 pontos por medida: caminhadas longas aparecem resumidas e não podem ser editadas.
Medidas feitas antes da 5.22 não têm desenho.

## Calendário e Sol e lua (5.22)

- **Calendário:** as luazinhas embaixo dos dias marcam lua nova (escura), quartos (metade) e cheia (clara).
- **Sol e lua:** Esquerda/Direita muda o dia, Cima/Baixo pula uma semana, OK volta para hoje. Mostra o nascer e o
  pôr do sol, a duração do dia, a fase da lua e as datas das próximas quatro mudanças de fase.

## Esquerda e Direita ao mesmo tempo

Até a 5.22, segurar Esquerda e Direita juntas por 3 segundos entrava no modo de gravação pelo fio: a tela ficava
preta e só o botão de reset trazia o aparelho de volta. Na 5.23 esse atalho saiu. O modo de gravação pelo fio
agora fica em MENU > Aparelho > Restaurar > Gravar pelo fio, com confirmação.

## Teclado na 5.22 e 5.23

Essas duas versões saíram com um defeito: nenhuma tecla responde. Não instale. A 5.24 volta à leitura do teclado
que funciona. Quem ficou preso numa delas: apertar o reset (se a versão ainda não tinha sido confirmada, o GPS
volta para a anterior) ou gravar pelo fio.

## Voltar para a versão anterior sem depender das teclas (5.26)

- **Depois de uma atualização:** o GPS pede a tecla OK para confirmar. Se nenhuma tecla do teclado for apertada em
  90 segundos, ele volta sozinho para a versão anterior. O botão de ligar e a seta Cima não confirmam.
- **A qualquer momento:** ligue o aparelho e continue segurando o botão de ligar. Aos 5 segundos aparece o aviso
  "Voltar de versão" com o número da versão de destino e a contagem; aos 15 segundos o GPS volta. Soltar antes
  cancela. Ele só volta para uma versão 5.24 ou mais nova (as anteriores não leem os dados de hoje, e a 5.22 e a
  5.23 têm o teclado mudo); sem uma assim, vai para a versão de fábrica.
- A 5.25 tinha essa função sem esses cuidados e não foi publicada.

## Modo de gravação pelo fio sem abrir o aparelho

A seta Cima está ligada ao mesmo pino do ponto GPIO0. Segurar Cima e dar um toque no reset (ou ligar segurando
Cima) deve colocar o processador no modo de gravação, sem precisar da ponte. Ainda não foi testado.
