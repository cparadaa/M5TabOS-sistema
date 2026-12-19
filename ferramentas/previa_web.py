#!/usr/bin/env python3
"""PREVIA DA WEB DO TAB5, no Mac, sem gravar nada no aparelho.

Serve as paginas REAIS de main/services/ (portal, Terminal, Editor, Camera,
Mesh, Rede e Radio) do mesmo jeito que o Tab5 serve, mas com DADOS DE MENTIRA.
Serve para ver e ajustar o visual e a navegacao no navegador do Mac: editou um
.html/.css/.js, aperta F5 (as paginas sao lidas do disco a cada pedido).

Como usar:
    python3 ferramentas/previa_web.py            # http://127.0.0.1:8765/
    python3 ferramentas/previa_web.py 9000       # outra porta

Rotas so da previa:
    POST /api/previa_fechar?app=Nome   simula "o app fechou no Tab5"
                                       (ex.: curl -X POST 'http://127.0.0.1:8765/api/previa_fechar?app=Mesh')

Tudo fica em memoria: nada e escrito em arquivo. Ao parar o servidor (Ctrl+C),
o estado some. Nao ha WebSocket: o SSH e a Tela ao vivo mostram "sem conexao".
So biblioteca padrao do Python 3.
"""
import json
import re
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

SERVICOS = Path(__file__).resolve().parent.parent / "main" / "services"
VAGAS = 4   # WEB_PARTES_MAX: apps abertos ao mesmo tempo no PC

# Nome do app -> (pasta, pagina). Mesma ordem do catalogo do Tab5.
APPS = {
    "Terminal": ("terminal", "tab5_terminal_web.html"),
    "Editor":   ("editor",   "berry_web.html"),
    "Camera":   ("camera",   "tab5_camera_web.html"),
    "Mesh":     ("mesh",     "tab5_mesh_web.html"),
    "Rede":     ("rede",     "tab5_lan_web.html"),
    "Rádio":    ("radio",    "tab5_webradio_web.html"),
}
PASTAS = {pasta: (nome, pagina) for nome, (pasta, pagina) in APPS.items()}
XTERM = {"xterm.js": ("xterm.js.gz", "application/javascript"),
         "xterm.css": ("xterm.css.gz", "text/css"),
         "addon-fit.js": ("addon-fit.js.gz", "application/javascript")}

# ---- o estado em memoria -----------------------------------------------------------------
INICIO = time.time()
abertos = ["Terminal"]   # na ordem em que abriram; o ultimo e o "ultimo" do /api/sistema

# Terminal: ate 3 consoles independentes (?t=0, 1, 2). O 0 e o do aparelho e nunca se libera.
# Cada um: linhas [tipo, texto], versao (sobe a cada mudanca) e a hora da ultima consulta.
CONSOLES_MAX = 3
PRAZO_CONSOLE = 60   # s sem consulta: o console extra se libera sozinho (como no Tab5)


def console_novo(n):
    return {"linhas": [[0, "M5tabOS (previa no Mac) - console %d" % (n + 1)], [0, "digite help para ver os comandos"]],
            "v": 1, "visto": time.time()}


consoles = {0: console_novo(0)}   # numero -> console; so os que existem estao aqui

# Editor: os scripts .be (nome -> texto)
MODELO = ("# nome: {n}\n# cor: 0x07FF\n\nvar toques = 0\n\ndef desenhar(tudo)\n"
          "  tela.texto(\"toques: \" + str(toques), 40, 40, 40)\nend\n\n"
          "def tocar(x, y)\n  toques += 1\n  sistema.redesenhar()\nend\n")
scripts = {n + ".be": MODELO.format(n=n) for n in ("Contador", "Relogio", "Lanterna", "Jogo da velha")}

# Mesh: nos, conversas e mensagens
agora = lambda: int(time.time())
NOS = [
    {"num": 1001, "nome": "MARI", "longo": "Maria (casa)", "id": "!0000a1b2", "hw": "T-Echo", "saltos": 0, "snr10": 85, "bat": 82, "mv": 4010, "idade": 120, "lat": -235500000, "lon": -466300000, "mqtt": False, "fav": True},
    {"num": 1002, "nome": "SERR", "longo": "Torre da serra", "id": "!0000c3d4", "hw": "RAK4631", "saltos": 1, "snr10": -35, "bat": 101, "mv": 0, "idade": 900, "lat": 0, "lon": 0, "mqtt": False, "fav": False},
    {"num": 1003, "nome": "ZEZE", "longo": "Ze do sitio", "id": "!0000e5f6", "hw": "Heltec V3", "saltos": 2, "snr10": -92, "bat": 47, "mv": 3790, "idade": 4000, "lat": 0, "lon": 0, "mqtt": False, "fav": False},
    {"num": 1004, "nome": "NUVM", "longo": "No da nuvem", "id": "!0000a7b8", "hw": "T-Beam", "saltos": 255, "snr10": 0, "bat": 0, "mv": 0, "idade": 30000, "lat": 0, "lon": 0, "mqtt": True, "fav": False},
]
for n in NOS:
    n["visto"] = agora() - n["idade"]
CANAIS = [{"idx": 0, "nome": "LongFast"}, {"idx": 1, "nome": "Familia"}]
MSGS = {  # chave "c0", "c1" ou "n<num>" -> mensagens (a mais antiga primeiro)
    "c0": [
        {"minha": False, "quando": agora() - 3600, "nome": "MARI", "de": 1001, "texto": "Bom dia, malha!", "envio": 0, "saltos": 0, "snr10": 85, "rssi": -60},
        {"minha": True, "quando": agora() - 3500, "nome": "eu", "de": 1, "texto": "Bom dia! Tudo certo por aqui.", "envio": 2},
        {"minha": False, "quando": agora() - 600, "nome": "SERR", "de": 1002, "texto": "Repetidor da serra no ar.", "envio": 0, "saltos": 1, "snr10": -35, "rssi": -95},
    ],
    "c1": [{"minha": False, "quando": agora() - 7200, "nome": "ZEZE", "de": 1003, "texto": "Chego as 18h.", "envio": 0, "saltos": 2, "snr10": -92, "rssi": -108}],
    "n1001": [{"minha": False, "quando": agora() - 1800, "nome": "MARI", "de": 1001, "texto": "Voce viu o sinal hoje?", "envio": 0, "saltos": 0, "snr10": 85, "rssi": -60}],
}

# Radio: favoritas e o que toca
RADIOS = [
    {"uuid": "r-0001", "nome": "Radio Jazz Brasil", "url": "http://exemplo.invalid/jazz", "codec": "MP3", "kbps": 128, "pais": "BR", "tags": "jazz,instrumental"},
    {"uuid": "r-0002", "nome": "Noticias 24h", "url": "http://exemplo.invalid/news", "codec": "AAC", "kbps": 64, "pais": "BR", "tags": "news"},
    {"uuid": "r-0003", "nome": "Rock Classico FM", "url": "http://exemplo.invalid/rock", "codec": "MP3", "kbps": 192, "pais": "US", "tags": "rock,classic"},
    {"uuid": "r-0004", "nome": "MPB de Sempre", "url": "http://exemplo.invalid/mpb", "codec": "MP3", "kbps": 128, "pais": "BR", "tags": "mpb"},
]
radio = {"toca": 0, "fase": "tocando", "pausada": False}

# Rede (LAN): um relatorio de mentira
APARELHOS = [
    {"ip": "192.168.1.1", "nome": "roteador", "fabricante": "Fabricante A", "mac": "AA:BB:CC:00:00:01", "tipo": "roteador", "gateway": True, "portas": [53, 80, 443], "servicos": ["http", "dns"], "upnp": ["Roteador"], "fonte": "dhcp"},
    {"ip": "192.168.1.20", "nome": "m5tab5", "fabricante": "Espressif", "mac": "AA:BB:CC:00:00:02", "tipo": "este", "este": True, "portas": None, "servicos": [], "upnp": [], "fonte": "local"},
    {"ip": "192.168.1.31", "nome": "tv-sala", "fabricante": "Fabricante B", "mac": "AA:BB:CC:00:00:03", "tipo": "tv", "novo": True, "detalhe": "Smart TV", "portas": [8008, 8009], "servicos": ["cast"], "upnp": [], "fonte": "mdns"},
    {"ip": "192.168.1.42", "nome": "celular-ana", "fabricante": "", "privado": True, "mac": "AA:BB:CC:00:00:04", "tipo": "celular", "ip_antes": "192.168.1.40", "portas": None, "servicos": [], "upnp": [], "fonte": "dhcp"},
    {"ip": "192.168.1.50", "nome": "impressora", "fabricante": "Fabricante C", "mac": "AA:BB:CC:00:00:05", "tipo": "impressora", "portas": [631, 9100], "servicos": ["ipp"], "upnp": [], "fonte": "mdns"},
]
RELATORIO = {
    "versao": 1, "vazio": False, "quando": 0, "duracao_ms": 14000, "parcial": False, "isolamento": False,
    "resumo": {"ssid": "CasaWifi", "bssid": "AA:BB:CC:11:22:33", "canal": 6, "rssi": -52, "seguranca": "WPA2", "padrao": "Wi-Fi 4",
               "pais": "BR", "ip": "192.168.1.20", "mascara": "255.255.255.0", "prefixo": 24, "gateway": "192.168.1.1",
               "dns": ["192.168.1.1", "1.1.1.1"], "ip_publico": "203.0.113.7", "mac": "AA:BB:CC:00:00:02"},
    "aparelhos": APARELHOS,
    "vizinhas": [{"ssid": "CasaWifi", "bssid": "AA:BB:CC:11:22:33", "canal": 6, "rssi": -52, "seguranca": "WPA2"},
                 {"ssid": "Vizinho5G", "bssid": "AA:BB:CC:44:55:66", "canal": 11, "rssi": -78, "seguranca": "WPA2"}],
    "historico": {"sumidos": [{"ip": "192.168.1.60", "nome": "notebook", "mac": "AA:BB:CC:00:00:09", "tipo": "computador"}]},
}


# ---- as respostas de cada app --------------------------------------------------------------
def json_sistema():
    return {
        "nome": "Tab5 (previa)", "versao": "previa", "ip": "127.0.0.1", "ssid": "CasaWifi",
        "bateria": {"pct": 76, "volts": 4.01, "mA": -310},
        "ligado_s": int(time.time() - INICIO) + 7500, "cpu_mhz": 240,
        "mem": {"interna_livre": 180000, "interna_total": 512000, "psram_livre": 21000000, "psram_total": 33554432},
        "ocioso_min": 10,
        "apps": [{"nome": n, "aberto": n in abertos, "pasta": p if n in abertos else ""} for n, (p, _) in APPS.items()],
        "ultimo": abertos[-1] if abertos else None,
    }


def liberar_vencidos():
    """O prazo do Tab5: console extra sem consulta ha PRAZO_CONSOLE s volta para a fila."""
    for t in [t for t, c in consoles.items() if t > 0 and time.time() - c["visto"] > PRAZO_CONSOLE]:
        del consoles[t]


def api_terminal(rota, q, corpo):
    """Devolve (resposta, codigo HTTP). 410 = o console da pagina foi liberado."""
    liberar_vencidos()
    if rota == "abrir":
        for t in range(CONSOLES_MAX):
            if t not in consoles:
                consoles[t] = console_novo(t)
                return {"ok": True, "t": t}, 200
        return {"ok": False, "msg": "sem console livre"}, 200
    # as demais rotas: ?t=N (padrao 0); invalido ou liberado = 410
    try:
        t = int(q.get("t", ["0"])[0])
    except ValueError:
        t = -1
    c = consoles.get(t)
    if c is None:
        return {"ok": False, "msg": "console liberado"}, 410
    c["visto"] = time.time()
    linhas = c["linhas"]
    if rota == "console":
        if q.get("v", ["-1"])[0] == str(c["v"]):
            return {}, 200   # nada mudou
        de = min(int(q.get("desde", ["0"])[0]), len(linhas))
        return {"linhas": linhas[de:], "de": de, "primeira": 0, "v": c["v"], "mais": False,
                "ocupado": False, "lendo": False, "oculto": False, "prompt": "tab5> "}, 200
    if rota == "enviar":
        linhas.append([0, "tab5> " + corpo])
        linhas.append([1, "(previa, console %d) comando recebido" % (t + 1)])
        c["v"] += 1
    elif rota == "limpar":
        linhas.clear()
        c["v"] += 1
    elif rota == "fechar":
        if t > 0:
            del consoles[t]
    return {"ok": True}, 200


def api_editor(rota, q, corpo, metodo):
    if rota == "scripts":
        return [{"nome": n, "bytes": len(t.encode())} for n, t in sorted(scripts.items())]
    if rota == "script":
        arq = q.get("arq", [""])[0]
        if metodo == "GET":
            return scripts.get(arq)   # texto puro; None = 404
        scripts[arq] = corpo
        return {"ok": True}
    if rota == "verificar":
        return {"ok": True}
    if rota == "rodar":
        scripts[q.get("arq", [""])[0]] = corpo
        return {"ok": True, "aberto": True}
    if rota == "navegador":
        return {"ativo": False}
    return {"ok": True}


def api_mesh(rota, q, corpo):
    if rota == "conversas":
        lista = []
        for c in CANAIS:
            m = MSGS.get("c%d" % c["idx"], [])
            lista.append({"canal": True, "idx": c["idx"], "no": 0, "nome": c["nome"], "sub": "canal %d" % c["idx"],
                          "ultima": m[-1]["quando"] if m else 0, "ultima_de": m[-1]["de"] if m else 0,
                          "previa": len(m), "nao_lidas": 2 if c["idx"] == 1 else 0})
        for n in NOS[:1]:
            m = MSGS.get("n%d" % n["num"], [])
            lista.append({"canal": False, "idx": 0, "no": n["num"], "nome": n["nome"], "sub": n["longo"],
                          "ultima": m[-1]["quando"], "ultima_de": m[-1]["de"], "previa": len(m), "nao_lidas": 0})
        return lista
    if rota == "msgs":
        chave = "c" + q["idx"][0] if q.get("c") else "n" + q.get("no", ["0"])[0]
        return MSGS.get(chave, [])
    if rota == "enviar":
        chave = "c" + q["idx"][0] if q.get("c") else "n" + q.get("no", ["0"])[0]
        MSGS.setdefault(chave, []).append({"minha": True, "quando": agora(), "nome": "eu", "de": 1, "texto": corpo, "envio": 5})
        return {"ok": True}
    if rota == "nos":
        return NOS
    if rota == "canais":
        return CANAIS
    if rota == "saude":
        return {"enlace": "cabo", "tem_metricas": True, "tem_local": True, "uso_canal10": 42, "airtime10": 8,
                "total": len(NOS), "online": 3, "rx": 120, "tx": 14, "ruins": 1}
    if rota == "estado":
        return {"eu_nome": "Tab5", "no_ar": True, "conv": 1, "msgs": sum(len(v) for v in MSGS.values()), "nao_lidas": 2, "envios": 0}
    return {"ok": True}


def api_radio(rota, q, corpo):
    r = RADIOS[radio["toca"]]
    if rota == "estado":
        return {"nome": r["nome"], "atual_nome": r["nome"], "atual_url": r["url"], "tem_atual": True,
                "fase": "pausada" if radio["pausada"] else radio["fase"], "formato": r["codec"], "kbps": r["kbps"], "hz": 44100,
                "titulo": "Faixa de mentira - Artista", "fav": True, "erro": "", "fav_versao": 1, "cat_versao": 1}
    if rota == "favoritas":
        return [dict(x, i=i, tocando=i == radio["toca"], fav=True) for i, x in enumerate(RADIOS)]
    if rota == "resultados":
        return {"fase": "pronto", "erro": "", "lista": [dict(x, i=i, tocando=False, fav=i < 2) for i, x in enumerate(RADIOS[2:] + RADIOS[:1])]}
    if rota == "tocar":
        i = int(q.get("i", ["0"])[0] or 0)
        radio.update(toca=i if i < len(RADIOS) else 0, pausada=False, fase="tocando")
    elif rota == "parar":
        radio.update(fase="parada", pausada=False)
    elif rota == "pausar":
        radio["pausada"] = not radio["pausada"]
    elif rota == "pular":
        radio["toca"] = (radio["toca"] + int(q.get("passo", ["1"])[0])) % len(RADIOS)
    return {"ok": True}


def api_rede(rota, q, corpo):
    if rota == "estado":
        return {"rodando": False, "tem_analise": True, "fase": "pronta", "modo": "analise", "n": len(APARELHOS),
                "pct": 100, "versao": 1, "etapa_id": "resumo", "erro": ""}
    if rota == "relatorio":
        return dict(RELATORIO, quando=agora() - 600)
    if rota == "arquivos":
        return {"lido": True, "arquivos": [{"id": "casa-1", "ssid": "CasaWifi", "quando": agora() - 86400, "n": 5, "novos": 1, "sumidos": 1}]}
    return {"ok": True}


# ---- o servidor ------------------------------------------------------------------------------
class Previa(BaseHTTPRequestHandler):
    server_version = "PreviaTab5"

    def enviar(self, codigo, tipo, dados, extra=None):
        if isinstance(dados, str):
            dados = dados.encode("utf-8")
        self.send_response(codigo)
        self.send_header("Content-Type", tipo + ("; charset=utf-8" if tipo.startswith("text") or "json" in tipo or "javascript" in tipo else ""))
        self.send_header("Content-Length", str(len(dados)))
        self.send_header("Cache-Control", "no-store")
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(dados)

    def json(self, obj, codigo=200):
        self.enviar(codigo, "application/json", json.dumps(obj, ensure_ascii=False))

    def arquivo(self, nome, tipo, extra=None):
        try:
            dados = (SERVICOS / nome).read_bytes()
            # Como o Tab5 em portugues: {{texto}} vira texto (o aparelho troca por tr(texto)).
            dados = re.sub(rb"\{\{([^{}\n]+?)\}\}", rb"\1", dados)
            self.enviar(200, tipo, dados, extra)
        except OSError:
            self.enviar(404, "text/plain", "arquivo nao encontrado: " + nome)

    def tratar(self, metodo):
        url = urlparse(self.path)
        q = parse_qs(url.query)
        tam = int(self.headers.get("Content-Length") or 0)
        corpo = self.rfile.read(tam).decode("utf-8", "replace") if tam else ""
        partes = [p for p in url.path.split("/") if p]

        # raiz: portal, tema e janelas
        if url.path == "/":
            return self.arquivo("tab5_web_portal.html", "text/html")
        if url.path == "/tema.css":
            return self.arquivo("tab5_web_tema.css", "text/css")
        if url.path == "/janelas.js":
            return self.arquivo("tab5_web_janelas.js", "application/javascript")
        if url.path == "/api/sistema":
            return self.json(json_sistema())
        if url.path == "/api/abrir":
            nome = q.get("app", [""])[0]
            if nome not in APPS:
                return self.json({"ok": False, "msg": "esse app nao abre no PC"}, 404)
            if nome not in abertos:
                if len(abertos) >= VAGAS:
                    return self.json({"ok": False, "msg": "sem vaga"})
                abertos.append(nome)
            return self.json({"ok": True, "pasta": APPS[nome][0]})
        if url.path == "/api/previa_fechar":
            nome = q.get("app", [""])[0]
            if nome in abertos:
                abertos.remove(nome)
            return self.json({"ok": True})
        if url.path == "/api/desligar":
            return self.json({"ok": True})

        # paginas e APIs dos apps: /<pasta>/...
        if partes and partes[0] in PASTAS:
            nome, pagina = PASTAS[partes[0]]
            if nome not in abertos:   # como o Tab5: app fechado, pasta fora do ar
                return self.enviar(503, "text/plain", "app fechado")
            resto = "/".join(partes[1:])
            if not resto:
                return self.arquivo(pagina, "text/html")
            if partes[0] == "terminal" and resto in XTERM:
                gz, tipo = XTERM[resto]
                return self.arquivo("xterm/" + gz, tipo, {"Content-Encoding": "gzip"})
            if partes[0] == "editor" and resto == "ajuda":
                return self.arquivo("berry_ajuda.html", "text/html")
            if partes[0] == "editor" and resto == "ajuda.md":   # ?en=1 = a traducao
                doc = "BERRY_API.en.md" if "en" in q else "BERRY_API.md"
                return self.enviar(200, "text/plain; charset=utf-8", (SERVICOS.parent.parent / "docs" / doc).read_bytes())
            if partes[0] == "camera" and resto == "quadro.jpg":
                return self.enviar(503, "text/plain", "sem quadro (a previa nao tem camera)")
            if resto.startswith("api/"):
                return self.api_app(partes[0], resto[4:], q, corpo, metodo)
        self.enviar(404, "text/plain", "nao existe: " + url.path)

    def api_app(self, pasta, rota, q, corpo, metodo):
        if pasta == "terminal":
            r, codigo = api_terminal(rota, q, corpo)
            return self.json(r, codigo)
        elif pasta == "editor":
            r = api_editor(rota, q, corpo, metodo)
            if r is None:
                return self.enviar(404, "text/plain", "script nao existe")
            if isinstance(r, str):
                return self.enviar(200, "text/plain", r)
        elif pasta == "mesh":
            r = api_mesh(rota, q, corpo)
        elif pasta == "radio":
            r = api_radio(rota, q, corpo)
        elif pasta == "rede":
            r = api_rede(rota, q, corpo)
        else:
            r = {"ok": True}   # o que nao da para imitar
        self.json(r)

    def do_GET(self):
        self.tratar("GET")

    def do_POST(self):
        self.tratar("POST")

    def log_message(self, formato, *args):
        sys.stderr.write("%s\n" % (formato % args))


def main():
    porta = int(sys.argv[1]) if len(sys.argv) > 1 else 8765
    servidor = ThreadingHTTPServer(("127.0.0.1", porta), Previa)
    print("Previa da web do Tab5: http://127.0.0.1:%d/  (Ctrl+C para parar)" % porta)
    try:
        servidor.serve_forever()
    except KeyboardInterrupt:
        print()


if __name__ == "__main__":
    main()
