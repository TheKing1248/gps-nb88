#!/usr/bin/env python3
"""Atualizador do GPS NB-88: abre uma pagina no navegador deste computador e envia o firmware
pelo Wi-Fi do GPS ou pelo cabo USB. So usa a biblioteca padrao (no Windows, o cabo pede pyserial)."""
import glob, hashlib, json, os, re, secrets, sys, threading, time, urllib.error, urllib.request, webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

REPO = "TheKing1248/gps-nb88"
GPS = os.environ.get("GPS_URL", "http://192.168.4.1")
PASTA = os.path.join(os.path.expanduser("~"), ".gps-nb88")
MAXIMO = 0x200000  # tamanho da particao
TOKEN = secrets.token_urlsafe(16)
estado = {"arquivo": None, "versao": None, "msg": "", "pct": -1, "ocupado": False}
trava = threading.Lock()
# o GPS e um endereco local: nunca passa por proxy
direto = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def conferir(dados):
    """Confere se e um firmware deste GPS e se nao esta corrompido; devolve a versao."""
    if not 288 < len(dados) <= MAXIMO or dados[0] != 0xE9:
        raise ValueError("isto nao e um firmware")
    campo = lambda ini: dados[ini:ini + 32].split(b"\0")[0].decode("ascii", "replace")
    if campo(80) != "nb88":  # cabecalho (24) + segmento (8) + esp_app_desc_t
        raise ValueError("este firmware nao e deste GPS")
    # a imagem assinada tem um bloco de 4096 bytes no fim; antes dele vem o SHA-256 anexado
    pos, fim = 24, None
    for _ in range(dados[1]):
        pos += 8 + int.from_bytes(dados[pos + 4:pos + 8], "little")
    fim = (pos + 16) // 16 * 16  # byte de checksum alinhado em 16
    if dados[23] and hashlib.sha256(dados[:fim]).digest() != dados[fim:fim + 32]:
        raise ValueError("arquivo corrompido (SHA-256 nao confere)")
    return campo(48)


def usar(dados, origem):
    versao = conferir(dados)
    os.makedirs(PASTA, exist_ok=True)
    caminho = os.path.join(PASTA, "nb88.bin")
    with open(caminho, "wb") as f:
        f.write(dados)
    estado.update(arquivo=caminho, versao=versao)
    return "Versao %s pronta (%s), %d KB, SHA-256 conferido." % (versao, origem, len(dados) // 1024)


def baixar_github():
    pede = lambda url: urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "atualizador-nb88"}), timeout=30)
    with pede("https://api.github.com/repos/%s/releases/latest" % REPO) as r:
        release = json.load(r)
    item = next((a for a in release["assets"] if a["name"] == "nb88.bin"), None)
    if not item:
        raise ValueError("a versao publicada nao tem o arquivo nb88.bin")
    with pede(item["browser_download_url"]) as r:
        dados = r.read(MAXIMO + 1)
    esperado = item.get("digest") or ""
    if esperado != "sha256:" + hashlib.sha256(dados).hexdigest():
        raise ValueError("o download nao confere com o SHA-256 do GitHub")
    return usar(dados, "GitHub " + release["tag_name"])


def firmware():
    if not estado["arquivo"]:
        raise ValueError("primeiro baixe do GitHub ou escolha um arquivo")
    with open(estado["arquivo"], "rb") as f:
        return f.read()


def enviar_wifi():
    dados = firmware()
    try:
        with direto.open(GPS + "/", timeout=5) as r:
            pagina = r.read(20000).decode("utf-8", "replace")
    except OSError:
        raise ValueError("nao achei o GPS: abra WI-FI no GPS e entre na rede LandMeter-GPS")
    antiga = re.search(r"Vers\S+ instalada: <b>([^<]*)", pagina)
    estado["msg"] = "Enviando pelo Wi-Fi (instalada: %s)..." % (antiga.group(1) if antiga else "?")
    pedido = urllib.request.Request(GPS + "/atualizar", data=dados, method="POST",
                                    headers={"Content-Type": "application/octet-stream", "X-GPS": "1"})
    try:
        with direto.open(pedido, timeout=180) as r:
            return r.read(500).decode("utf-8", "replace")
    except urllib.error.HTTPError as e:
        raise ValueError(e.read(300).decode("utf-8", "replace"))
    except OSError:  # o GPS fecha a conexao ao recusar: o motivo fica na tela dele
        raise ValueError("o GPS recusou o arquivo ou a conexao caiu; veja o motivo na tela do GPS")


class Serial:
    """Porta serial minima: termios no Mac/Linux, pyserial no Windows."""
    def __init__(self, porta):
        if os.name == "nt":
            import serial
            self.s, self.fd = serial.Serial(porta, 115200, timeout=0.2, write_timeout=20), None
            return
        import termios, tty
        self.s, self.fd = None, os.open(porta, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        try:
            tty.setraw(self.fd)
            termios.tcflush(self.fd, termios.TCIOFLUSH)
        except Exception as e:  # termios.error nao e OSError: fecha a porta e passa para a proxima
            os.close(self.fd)
            raise OSError(str(e))

    def escrever(self, b):
        if self.s:
            self.s.write(b)
            return
        import select
        fim = time.time() + 20
        while b:
            if time.time() > fim or not select.select([], [self.fd], [], 1)[1]:
                if time.time() > fim:
                    raise ValueError("o GPS parou de receber")
                continue
            b = b[os.write(self.fd, b):]

    def ler(self, espera):
        """Le o que chegar em ate 'espera' segundos."""
        if self.s:
            self.s.timeout = espera
            return self.s.read(1) + self.s.read(self.s.in_waiting)
        import select
        return os.read(self.fd, 256) if select.select([self.fd], [], [], espera)[0] else b""

    def resposta(self, fim, espera=20):
        """Espera o texto 'fim' ('.' ou '\\n'); devolve o que veio ate ele."""
        t, limite = b"", time.time() + espera
        while fim not in t:
            if time.time() > limite:
                raise ValueError("o GPS nao respondeu")
            t += self.ler(0.2)
            if b"ERRO" in t and b"\n" in t:
                raise ValueError(t.decode("utf-8", "replace").strip())
        return t.decode("utf-8", "replace").strip()

    def fechar(self):
        self.s.close() if self.s else os.close(self.fd)


def portas():
    if os.name == "nt":
        try:
            from serial.tools import list_ports
        except ImportError:
            raise ValueError("no Windows, instale o pyserial: py -m pip install pyserial")
        return [p.device for p in list_ports.comports() if p.vid == 0x303A]
    if sys.platform == "darwin":
        return portas_mac()
    achadas = []
    for porta in glob.glob("/dev/ttyACM*"):  # Linux: o fabricante esta em /sys
        for nivel in ("device/../idVendor", "device/../../idVendor"):
            try:
                with open(os.path.join("/sys/class/tty", os.path.basename(porta), nivel)) as f:
                    if f.read().strip().lower() == "303a":
                        achadas.append(porta)
                    break
            except OSError:
                continue
    return achadas


def portas_mac(texto=None):
    """Portas seriais dos aparelhos USB do fabricante 303A (o GPS), lidas do ioreg.
    Se o ioreg nao puder ser lido, volta a tentar todas as portas, como antes."""
    import re
    todas = glob.glob("/dev/cu.usbmodem*")
    if texto is None:
        try:
            import subprocess
            texto = subprocess.run(["/usr/sbin/ioreg", "-r", "-c", "IOUSBHostDevice", "-l", "-w0"],
                                   capture_output=True, text=True, timeout=10).stdout
        except Exception:
            return todas
        if not texto.strip():
            return todas
    achadas = []
    # cada aparelho comeca numa linha "+-o nome <class IOUSBHostDevice"; o que vem depois, ate o proximo, e dele
    for bloco in re.split(r"(?m)^.*\+-o .*<class IOUSBHostDevice.*$", texto)[1:]:
        if re.search(r'"idVendor" = 12346\b', bloco):  # 0x303A
            achadas += re.findall(r'"IOCalloutDevice" = "([^"]+)"', bloco)
    if "idVendor" not in texto:  # saida num formato inesperado: melhor tentar todas do que nenhuma
        return todas
    return [p for p in achadas if p.startswith("/dev/cu.")]


def enviar_cabo():
    dados = firmware()
    for porta in portas():
        try:
            s = Serial(porta)
        except OSError:
            continue
        try:
            s.escrever(b"\nNB88?\n")
            ola = s.resposta(b"\n", 2)
            if not ola.startswith("NB88 "):
                continue
            estado["msg"] = "Enviando pelo cabo (instalada: %s)..." % ola[5:]
            s.escrever(b"ENVIAR %d\n" % len(dados))
            s.resposta(b"\n")
            for i in range(0, len(dados), 4096):
                bloco = dados[i:i + 4096]
                s.escrever(bloco)
                s.resposta(b"." if i + 4096 < len(dados) else b"\n", 30)
                estado["pct"] = min(99, (i + len(bloco)) * 100 // len(dados))
            return "Gravado e conferido. O GPS vai reiniciar: quando a tela voltar, aperte a tecla OK."
        except ValueError as e:
            if "nao respondeu" in str(e) and estado["pct"] < 0:
                continue  # outra porta qualquer
            raise
        finally:
            s.fechar()
    raise ValueError("nao achei o GPS no cabo: no GPS abra MODO USB e ligue o cabo (se um envio acabou de falhar, espere 10 segundos)")


def salvar_dados():
    """Baixa os arquivos do GPS e confere cada um com o SHA-256 que o GPS calculou."""
    def pegar(nome):
        with direto.open(GPS + "/" + nome, timeout=15) as r:
            return r.read(4 << 20)  # o mapa de 2000 pontos passa de 200 KB
    try:
        lista = pegar("sha256.txt")
        somas = dict(reversed(linha.split("  ", 1)) for linha in lista.decode().splitlines() if "  " in linha)
        arquivos = {}
        for nome in ("pontos.csv", "areas.csv", "pontos.kml", "diagnostico.txt"):
            arquivos[nome] = pegar(nome)
            if hashlib.sha256(arquivos[nome]).hexdigest() != somas.get(nome):
                raise ValueError("%s chegou diferente do original; tente de novo" % nome)
    except urllib.error.HTTPError:
        raise ValueError("o firmware do GPS nao tem a conferencia (precisa da versao 5.12)")
    except OSError:
        raise ValueError("nao achei o GPS: abra WI-FI no GPS e entre na rede LandMeter-GPS")
    pasta = os.path.join(os.path.expanduser("~"), "Downloads", time.strftime("gps-nb88-%Y%m%d-%H%M%S"))
    os.makedirs(pasta, exist_ok=True)
    arquivos["sha256.txt"] = lista
    for nome, dados in arquivos.items():
        with open(os.path.join(pasta, nome), "wb") as f:
            f.write(dados)
    return "Quatro arquivos conferidos e salvos em " + pasta


def executar(funcao):
    with trava:
        if estado["ocupado"]:
            return
        estado.update(ocupado=True, msg="Aguarde...", pct=-1)

    def tarefa():
        try:
            estado["msg"] = funcao()
        except Exception as e:
            estado["msg"] = "ERRO: %s" % e
        estado.update(ocupado=False, pct=-1)
    threading.Thread(target=tarefa, daemon=True).start()


PAGINA = """<!doctype html><meta charset=utf-8><meta name=viewport content="width=device-width">
<title>Atualizador GPS NB-88</title>
<style>body{font-family:sans-serif;max-width:34em;margin:2em auto;padding:0 1em}
button,input{font-size:18px;margin:4px 0}button{padding:8px 14px}#m{padding:12px;background:#eee;min-height:1.4em}
progress{width:100%}</style>
<h2>Atualizador GPS NB-88</h2>
<h3>1. Escolher a versao</h3>
<p>Com internet: <button onclick="p('github')">Baixar a mais nova do GitHub</button>
<p>Ou um arquivo: <input type=file id=a accept=.bin onchange=arquivo()>
<h3>2. Enviar para o GPS</h3>
<p><b>Wi-Fi:</b> no GPS abra WI-FI e conecte este computador na rede LandMeter-GPS.<br>
<button onclick="p('wifi')">Enviar pelo Wi-Fi</button>
<p><b>Cabo:</b> no GPS abra MODO USB e ligue o cabo USB.<br>
<button onclick="p('cabo')">Enviar pelo cabo</button>
<h3>Dados do GPS (pontos, areas, mapa e diagnostico)</h3>
<p>Com o computador na rede LandMeter-GPS: <button onclick="p('dados')">Salvar e conferir os arquivos</button>
<p id=m></p><progress id=g max=100 value=0></progress>
<p>Quando a tela do GPS voltar, aperte uma tecla. Sem isso a versao anterior volta.
<script>
const T='__TOKEN__';
function p(acao,corpo){return fetch('/'+acao,{method:'POST',headers:{'X-Token':T},body:corpo})}
function arquivo(){if(a.files[0])p('arquivo',a.files[0]);a.value=''}
setInterval(()=>fetch('/estado',{headers:{'X-Token':T}}).then(r=>r.json()).then(e=>{
m.textContent=e.msg;g.value=e.pct<0?0:e.pct;g.style.visibility=e.pct<0?'hidden':'visible';
document.querySelectorAll('button,input').forEach(b=>b.disabled=e.ocupado)}).catch(()=>m.textContent='O programa foi fechado.'),500)
</script>"""


class Pagina(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def responder(self, codigo, tipo, corpo):
        self.send_response(codigo)
        self.send_header("Content-Type", tipo + "; charset=utf-8")
        self.send_header("Content-Length", str(len(corpo)))
        self.end_headers()
        self.wfile.write(corpo)

    def local(self):
        # recusa nomes de outros sites apontando para este computador (DNS rebinding)
        return self.headers.get("Host", "") == "127.0.0.1:%d" % self.server.server_port

    def autorizado(self):
        return self.local() and secrets.compare_digest(self.headers.get("X-Token", ""), TOKEN)

    def do_GET(self):
        if self.path == "/" and self.local():
            return self.responder(200, "text/html", PAGINA.replace("__TOKEN__", TOKEN).encode())
        if self.path == "/estado" and self.autorizado():
            return self.responder(200, "application/json", json.dumps(
                {k: estado[k] for k in ("msg", "pct", "ocupado")}).encode())
        self.responder(404, "text/plain", b"nao")

    def do_POST(self):
        if not self.autorizado():
            return self.responder(403, "text/plain", b"nao")
        n = int(self.headers.get("Content-Length") or 0)
        if n > MAXIMO:
            return self.responder(413, "text/plain", b"grande demais")
        corpo = self.rfile.read(n)
        acoes = {"/github": baixar_github, "/wifi": enviar_wifi, "/cabo": enviar_cabo, "/dados": salvar_dados,
                 "/arquivo": lambda: usar(corpo, "arquivo")}
        if self.path not in acoes:
            return self.responder(404, "text/plain", b"nao")
        if self.path in ("/github", "/arquivo") and not estado["ocupado"]:
            estado.update(arquivo=None, versao=None)  # se falhar, nao sobra a escolha anterior
        executar(acoes[self.path])
        self.responder(200, "text/plain", b"ok")


def main():
    servidor = ThreadingHTTPServer(("127.0.0.1", int(os.environ.get("PORTA", "0"))), Pagina)
    url = "http://127.0.0.1:%d/" % servidor.server_port
    print("Atualizador aberto em", url, "\nFeche esta janela para sair.")
    if "--sem-navegador" not in sys.argv:
        webbrowser.open(url)
    try:
        servidor.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
