# Análise da rede — desenho decidido (2026-11-16, com o consultor-opus)

Ao chegar numa rede, o Tab5 analisa e mostra: resumo, redes em volta,
aparelhos (IP, MAC, fabricante, nome, tipo) e topologia. Dá para ver no app
"Rede" e no navegador (`/rede/`). Inspirado no analisador do Raspberry do
usuário. Não aproveitamos nmap, SQLite nem o login no roteador.

## Nomes

| peça | nome |
|---|---|
| serviço | `main/services/tab5_lan.*`, API `tab5_lan_*` |
| comando | `lan` (`rede` não existe no console, mas o módulo Berry `rede` já é HTTP) |
| Berry | módulo `lan`, global como `webradio` |
| app | `main/app_lan/app_lan.cpp`, `APP_LAN`, nome na tela **"Rede"**, app do sistema |
| parte de fundo | `.nome = "Rede"` |
| web | `tab5_lan_web.*`, prefixo `/rede/` |
| cartão | `/sdcard/apps/Rede/` |

## Como cada coisa é descoberta

- **Resumo:** `tab5_rede_ip()` (IP, máscara, gateway, DNS) mais o novo
  `tab5_wifi_ap()` (bssid, canal, segurança, rssi, padrão), que lê o cache já
  feito a cada 5 s.
- **Redes em volta:**
  - `tab5_wifi_vizinhas()`, por BSSID (até 40, PSRAM);
  - `tab5_wifi_procurar_conectado()` não mexe no I2C e não troca de rede.
  - O C6 só vê 2,4 GHz.
- **Aparelhos:**
  - `tab5_rede_arp_varrer_faixa(primeiro, ultimo, achou, ctx, parar,
    progresso)` só na faixa real; o `tab5_rede_arp_varrer()` antigo vira
    invólucro dela.
  - A tabela ARP do lwIP tem 10 entradas: lotes de 8 a cada 400 ms (≈13 s
    num /24).
  - Rede maior que /24: só o /24 do aparelho, mais o gateway, marcado
    `parcial`.
- **Nomes:** um socket UDP só, lwIP cru, com parser DNS próprio e limites
  conferidos. A prioridade é a ordem abaixo:
  1. mDNS: PTR reverso unicast a `ip:5353` (legacy unicast, RFC 6762 §6.7).
  2. NetBIOS: NBSTAT a `ip:137`.
  3. PTR ao DNS da rede, só se esse DNS estiver dentro da sub-rede (nunca
     mandar IP privado para 8.8.8.8).
  - No máximo 6 perguntas pendentes (`UDP_RECVMBOX_SIZE`).
- **IP público por DNS:** `A myip.opendns.com` @208.67.222.222; se falhar,
  `TXT CH whoami.cloudflare` @1.1.1.1. Sem TLS e sem dado do usuário.
- **Fabricante (OUI):**
  - tabela reduzida embutida na flash (marcas comuns com todos os OUIs
    delas; ≤100 KB);
  - gerada por `ferramentas/gerar_oui.py` a partir de
    `terceiros/ieee/oui.csv` e de `ferramentas/oui_marcas.txt`;
  - o `.cpp` gerado fica no repositório;
  - MAC com o bit 0x02 é "MAC privado (celular?)".
- **Tipo, na fase 1:** heurística por gateway, o próprio Tab5, fabricante e
  palavras do nome. As portas e o SSDP refinam na fase 2.

## Dados e fluxo

- O resultado fica na PSRAM (≈30 KB): até 254 aparelhos e 40 vizinhas.
  - Tem trava e uma versão atômica.
  - Fica guardado depois que o fundo termina.
- Parte de fundo "Rede": pilha de 6 KB interna, perfil `{radio}` e
  `RECURSO_REDE`. Termina sozinha.

| etapa | % | tempo |
|---|---|---|
| resumo | 0–5 | <0,2 s |
| redes em volta | 5–15 | 2–4 s |
| aparelhos (ARP + fabricante) | 15–65 | ~13 s |
| nomes + tipo | 65–90 | 4–10 s |
| IP público | 90–97 | <1 s |
| salvar | 97–100 | <1 s |

- **Cancelar:** o X do fundo. Os sockets têm `SO_RCVTIMEO` de 100 ms. Uma
  análise cancelada não salva.
- **Memória:** antes das etapas 3 a 5, exige maior bloco interno ≥ 16 KB,
  livre ≥ 60 KB e nível diferente de CRÍTICO.
- **Wi-Fi:** a cada etapa confere se ainda está conectado e com o mesmo
  gateway.
- **Isolamento de clientes:** se o ARP só achar o gateway, o app avisa que a
  rede pode isolar os aparelhos.

## Relatório no cartão

- `/sdcard/apps/Rede/<id>.json` (a última análise) e `<id>_anterior.json`.
  O `id` é o MAC do gateway em hex; se não houver, o BSSID.
- `indice.tsv`: `id  ssid  quando  n`.
- Grava pelo `tab5_sd_substituir`, no próprio laço de fundo.
- O serializador é um só (`tab5_lan_relatorio.cpp`, saída por callback,
  escape com `tab5_web_json_texto`) e serve o cartão, a web e o console. Um
  aparelho por linha.

## Página `/rede/`

- `GET /api/estado` (a cada 1 s) e `GET /api/relatorio` (chunked;
  `?baixar=1` salva o arquivo).
- `POST /api/analisar` e `POST /api/cancelar` (exigem X-Tab5).
- Abas: Resumo, Redes em volta (barras por canal), Aparelhos (tabela
  ordenável e filtro) e Topologia (SVG montado no navegador). Qualidade e
  Histórico aparecem como "fase 2".
- Texto que vem da rede só entra por `textContent`.

## Riscos e o que fica fora

- **Alarme de TI:** a análise só roda quando o usuário toca em Analisar, com
  o aviso "analise só redes suas ou com permissão". As portas ficam num botão
  separado e devagar, na fase 2.
- **Privacidade:** MACs e nomes de outras pessoas ficam só no cartão (só a
  última análise e a anterior), e `lan apagar` apaga. Nada vai para a cópia
  pública.
- **Vagas web:** são 4 (`WEB_PARTES_MAX`). Sem vaga, a página mostra o erro.
- **Fora:** 5 GHz, IPv6, sistema operacional, login em roteador,
  monitoramento contínuo, varrer /16.

## Fases

1. Resumo, redes em volta, aparelhos com fabricante e nome, tipo
   heurístico, topologia, relatório (atual e anterior), console, web, app
   e Berry.
2. Portas (botão separado), SSDP/UPnP, mDNS por multicast, ping, perda,
   traceroute, velocidade, IP público por HTTPS de reserva e aviso de
   aparelho novo ou sumido.

## Estado
- Fase 1 feita e testada no aparelho (berry), em 16/11/2026: na rede de casa
  levou 19 s e achou 17 aparelhos e 30 redes.
- Etapa estável `etapa_id` (`tab5_lan_etapa_id()`) e `duracao_ms` no estado.
- Em aberto:
  - conferir o app com o dedo;
  - a heurística marca Intelbras sem nome como "equip. de rede".

---

# Fase 2 — desenho decidido (2026-11-17, com o consultor-opus)

## Fluxo: uma parte de fundo "Rede", três modos (um por vez)
1. **ANALISE**: a de hoje, mais a etapa nova **serviços** (SSDP + mDNS
   multicast) e a **comparação com a anterior** (histórico).
   - Barra: resumo 0–5, redes 5–13, aparelhos 13–58, nomes 58–78,
     serviços 78–90, IP 90–97, salvar 97–100.
2. **PORTAS**: botão separado.
3. **QUALIDADE**: botão separado.
- PORTAS e QUALIDADE exigem análise pronta DESTA rede na memória
  (`g_lan.tem_analise`, não a `fase`).
- Ao terminar, regravam o relatório SEM girar para `_anterior`.
- ANALISE nova zera portas e qualidade.
- Pilha do fundo: 6 → 8 → **10 KB** interna (com 8 KB sobrou só 1,3 KB no TLS) (medir `uxTaskGetStackHighWaterMark`
  no fim de cada modo; se sobrar < 1 KB, 10 KB). Nunca pilha na PSRAM.

## Portas (ação PORTAS)
- 24 portas fixas, bit i = porta i: 22, 23, 53, 80, 139, 443, 445, 515,
  554, 631, 1883, 3389, 5000, 6668 (Tuya/Izy), 7000, 8000, 8008, 8009,
  8080, 8443, 9100, 34567, 37777 (Dahua/Mibo), 62078.
- TCP connect não bloqueante:
  - no máximo 4 sockets, um `select` só;
  - 800 ms por porta;
  - ≥ 50 ms entre aberturas;
  - um aparelho por vez;
  - pula o Tab5.
- Porta aberta fecha com `SO_LINGER {1,0}` (RST; `CONFIG_LWIP_SO_LINGER=y`
  no sdkconfig.defaults).
- `socket()` falhou: espera 200 ms e tenta 1 vez; se falhar de novo, o
  aparelho fica sem `LAN_F_PORTAS` (não é erro).
- Tempo: 30–60 s típico, ~100 s no pior caso. Cancela em < 100 ms.
- Intervalo mínimo de **60 s** entre duas varreduras (no serviço).
- Barra: 0–90 portas, 90–97 refaz os tipos, 97–100 salvar. Grava a bitmask,
  `LAN_F_PORTAS` e a versão a cada aparelho.
- Disparo:
  - app com dois toques (o segundo em até 3 s);
  - web com `confirm()`;
  - console `lan portas sim` (sem "sim" só mostra o aviso);
  - Berry `lan.portas()`.
- Aviso: "Verificar portas abre conexões em 24 portas de cada aparelho
  (cerca de 1 min). Em rede de empresa isso pode disparar alarme de
  segurança. Só faça em rede sua ou com permissão."
- **Banner** (só na ação PORTAS, só com 80/8080 aberta e `detalhe` vazio):
  - `GET / HTTP/1.0` + `Host`, no máximo 2 KB e 1,5 s;
  - sem redirecionamento, sem TLS;
  - guarda `Server:` e `<title>` limpos (≤ 47) em `detalhe`.
  - O mini-HTTP (`tab5_lan_http.cpp`, `lan_http_get`) também serve o XML do
    SSDP.

## SSDP (etapa serviços)
- UDP efêmero, `IP_MULTICAST_TTL=2`, `IP_MULTICAST_IF` = o nosso IP. Não
  entra no grupo.
- `M-SEARCH` 239.255.255.250:1900, `ST: upnp:rootdevice`, `MX: 1`. **Nunca
  `ssdp:all`** (a fila UDP só guarda 6 pacotes).
- Manda 2 vezes (300 ms entre elas) e escuta 2 s, esvaziando a fila
  depressa.
- Lê `LOCATION`, `SERVER` e `ST`. Casa pelo IP de origem, 1 LOCATION por
  IP, e liga `LAN_F_SSDP`.
- XML:
  - só `http://`, com o host igual ao IP que respondeu (e na sub-rede);
  - 2 s, ≤ 8 KB, ≤ 12 por análise;
  - tags `deviceType` (vira os bits `LAN_U_*`), `friendlyName`,
    `manufacturer` e `modelName`, primeira ocorrência;
  - decodifica as 5 entidades e limpa o UTF-8.
- `detalhe` = "manufacturer modelName" (ou o friendlyName). O friendlyName
  vira nome se o aparelho não tiver (fonte `'u'`).

## mDNS multicast (etapa serviços)
- Legacy unicast: de porta efêmera para 224.0.0.251:5353, TTL 255. Sem bind
  na 5353 e sem grupo.
- Uma pergunta PTR por pacote, um id por tipo; 13 tipos (`uint16_t
  servicos`): `_googlecast`, `_airplay`, `_raop`, `_ipp`, `_printer`,
  `_hap`, `_matter`, `_spotify-connect`, `_smb`, `_companion-link`,
  `_amzn-wplay`, `_workstation`, `_ssh` (todos `._tcp`).
- ~300 ms por tipo (~4 s no total). Casa pelo id; o IP de origem diz de
  que aparelho é.
- Nunca `_services._dns-sd._udp`.
- Nome da instância (1º rótulo) vira nome se o aparelho não tiver (fonte
  `'m'`). Do TXT, só `md=`, `model=`, `rpMd=`, `ty=` e `fn=`, que vão para
  `detalhe` se ele estiver vazio.
- O parser DNS sai de `tab5_lan_nomes.cpp` para `tab5_lan_dns.cpp/.hpp`
  (`lan_dns_*`, buffer por parâmetro).

## Tipo refinado (`tab5_lan_tipo.cpp`, tabela de dados)
- Ordem: gateway/Tab5 → palavras do nome → regras abaixo (a primeira que
  bate ganha) → marcas → MAC privado = celular.
- Tipo novo **`LAN_TIPO_NAS`** ("armazenamento", id `"nas"`) no FIM do enum.
- Cada regra: mDNS (um dos) E portas (uma das) E texto (detalhe/SSDP) E
  marca. Condição vazia não conta.

| # | mDNS | UPnP | portas | texto | marca | tipo |
|---|---|---|---|---|---|---|
| 1 | ipp, printer | | | | | impressora |
| 2 | airplay | | | AppleTV | | TV |
| 3 | airplay, raop | | | AudioAccessory, HomePod | | caixa de som |
| 4 | companion-link | | | iPhone, iPad | | celular |
| 5 | companion-link, airplay | | | Mac | | computador |
| 6 | googlecast | | | Google Home, Nest, Speaker, Audio | | caixa de som |
| 7 | googlecast | | | | | TV |
| 8 | amzn-wplay | | | AFT | | TV |
| 9 | amzn-wplay | | | | | caixa de som |
| 10 | | ZonePlayer | | | | caixa de som |
| 11 | airplay | | | | não-Apple | TV |
| 12 | raop, spotify-connect | | | | | caixa de som |
| 13 | hap, matter | | | | | casa |
| 14 | | MediaServer | 445, 5000 | | Synology, QNAP, WD, Seagate | NAS |
| 15 | | | 5000 E 445 | | | NAS |
| 16 | | | 9100, 631, 515 | | | impressora |
| 17 | | | 554, 37777, 34567 | | | câmera |
| 18 | | | 80, 8000 | camera, IPC, NVR, DVR, Mibo, WEB SERVICE | | câmera |
| 19 | | MediaRenderer, Dial | 8008, 8009 | | | TV |
| 20 | | | 62078 | | | celular |
| 21 | | | 6668 | | | casa |
| 22 | | IGD, WLANAccessPoint | | | | rede |
| 23 | | | 53 E (80 ou 443) | Twibi, mesh, roteador, AP | | rede |
| 24 | smb, workstation, ssh | | 3389, 445, 22 | | | computador |
| 25 | | | 1883 | | | casa (fraca, por último) |

## Qualidade (ação QUALIDADE, ~30 s, até ~20 MB)
- **Ping:** `tab5_rede_ping()` novo em `tab5_rede.cpp`.
  - ICMP cru, como o traceroute, na própria tarefa (sem `esp_ping`); o
    `ping_um` do `console_rede.cpp` passa a usá-lo.
  - Gateway: 20 pacotes, um a cada 200 ms, 1 s de espera.
  - Internet: 1.1.1.1 × 20; se perder 100%, 8.8.8.8.
  - Mede mín/méd/máx, jitter (média de |Δrtt|) e perda.
- **DNS:** pergunta direta ao `resumo.dns[0]` com `example.com`,
  `wikipedia.org` e `cloudflare.com`. Guarda a mediana e o máximo em ms
  (-1 se falhou).
- **Traceroute:** o `tab5_rede_traceroute("8.8.8.8", 12, ...)` que já
  existe. Até 12 saltos (ip, ms).
- **Velocidade:** `https://speed.cloudflare.com/__down?bytes=20000000` pelo
  `tab5_rede_http`.
  - Descarta o 1º segundo e corta em 8 s.
  - Só download.
  - Texto: "o máximo que o Tab5 recebe (Wi-Fi 2,4 GHz pelo C6); não é a
    velocidade do seu plano".
- **Barra:** ping gateway 0–20, ping internet 20–40, DNS 40–45, traceroute
  45–70, velocidade 70–97, salvar 97–100.
- **Resumo de uma linha:**
  - gateway: < 10 ms bom, < 30 ms ok; perda > 2% é ruim;
  - internet: < 40 ms bom, < 100 ms ok;
  - gateway ruim = Wi-Fi; gateway bom e internet ruim = provedor.
- **IP público por HTTPS de reserva** (na ANALISE, só se os 2 DNS falharem):
  `https://speed.cloudflare.com/cdn-cgi/trace`, ≤ 512 B, linha `ip=`.

## Histórico (no salvar da ANALISE)
- Lê o `<id>.json` velho (PSRAM) → compara (cJSON, aceita v1 e v2; só
  `aparelhos[].mac/ip/nome/tipo/privado`, até 254) → serializa → grava
  `_anterior`, o atual e o índice.
- **Chave = MAC.**
  - Novo: `LAN_F_NOVO`.
  - Sumiu: até 32 em `g_lan.sumidos`; só informa, nunca avisa.
  - Mudou de IP: `LAN_F_MUDOU_IP` + `ip_antes[16]`.
  - MAC privado que não casa: procura um privado sumido com o mesmo nome
    (é o mesmo aparelho). Privado novo sem nome não entra no aviso.
  - O Tab5 fica fora.
- **Aviso** (havia anterior e ≥ 1 novo de verdade): `NOTIF_INFO` por
  `notif_publicar_prazo(..., 6 h)`, ligado ao app "Rede": "N aparelhos novos
  na rede <ssid>". Se o nome "Rede" conflitar no registro, usa "Rede: novos".
  Primeira análise: sem aviso.
- `indice.tsv` ganha as colunas 5 e 6 (novos, sumidos), opcionais na
  leitura.
- O índice lido no salvar fica em `g_lan.arquivos[16]`.
  `tab5_lan_arquivos_memoria()` não bloqueia (-1 = ainda não leu).

## API e formato
- `tab5_lan.hpp`:
  - constantes `TAB5_LAN_N_PORTAS 24`, `TAB5_LAN_DETALHE 40`,
    `TAB5_LAN_SUMIDOS_MAX 32`, `TAB5_LAN_SALTOS_MAX 12`;
  - `TAB5_LAN_PORTAS[]`, `tab5_lan_porta_nome(i)`, `tab5_lan_servico_id(bit)`;
  - bits `LAN_S_*` (13) e `LAN_U_*` (igd, ap, renderer, server, dial,
    zoneplayer, camera, printer);
  - flags `LAN_F_PORTAS 0x08`, `LAN_F_NOVO 0x10`, `LAN_F_MUDOU_IP 0x20`,
    `LAN_F_SSDP 0x40`.
- **Aparelho** ganha `uint32_t portas`, `uint16_t servicos`, `uint8_t upnp`,
  `char detalhe[40]`, `char ip_antes[16]`, e a fonte de nome `'u'`.
- **Etapas novas:** `servicos`, `portas`, `ping`, `dns`, `traceroute`,
  `velocidade`.
- **Modo:** `tab5_lan_modo_t {LAN_M_ANALISE, LAN_M_PORTAS, LAN_M_QUALIDADE}`.
- **Estado** ganha `modo`, `tem_analise`, `tem_anterior`, `n_novos`,
  `n_sumidos`, `n_mudou_ip`, `portas_quando` e `tem_qualidade`. O
  `duracao_ms` é o da ação atual; a duração da análise fica guardada à
  parte e vai para o JSON.
- **Tipos novos:** `tab5_lan_qualidade_t` (quando, ping gw/inet, inet_alvo,
  dns_ms, dns_max_ms, saltos[12] {ip, ms}, chegou, down_kbps, down_bytes,
  down_ms, erro_vel) e `tab5_lan_sumido_t {ip, mac, nome, tipo}`.
- **Funções novas:** `tab5_lan_verificar_portas()`,
  `tab5_lan_testar_qualidade()`, `tab5_lan_qualidade(&q)`,
  `tab5_lan_sumidos(dest, max)` e `tab5_lan_arquivos_memoria(dest, max)`.
- `tab5_rede.hpp`: `tab5_rede_ping_t {enviados, recebidos, min, med, max,
  jitter}` e `tab5_rede_ping(alvo, n, intervalo_ms, espera_ms, &r, parar)`.
- **JSON `"versao":2`:**
  - no topo: `historico {anterior, novos, mudou_ip, sumidos[]}`,
    `portas_quando` e `qualidade {...}|null`;
  - por aparelho: `portas [..]|null`, `servicos[]`, `upnp[]`, `detalhe`,
    `novo` e `ip_antes`;
  - cada `o.f()` abaixo de 512 B (partir a linha); `RELATORIO_MAX` 160 KB.
- **Web:** `POST /api/portas`, `POST /api/qualidade`, `GET /api/arquivos`,
  `POST /api/apagar?id=`.
  - `/api/estado` ganha `modo`, `n_novos`, `n_sumidos`, `n_mudou_ip`,
    `tem_analise`, `tem_portas` e `tem_qualidade`.
  - Abas Qualidade (cartões + saltos) e Histórico (novos, sumidos, mudou de
    IP; índice com apagar).
  - Aparelhos ganha portas, detalhe, NOVO e o botão "Verificar portas"
    (`confirm`).
- **App:**
  - Aparelhos: botão "Verificar portas" (dois toques), uma 2ª linha com
    portas e detalhe, a marca NOVO, e a porta 23 em vermelho "telnet aberto
    (inseguro)".
  - Qualidade: botão e resultado.
  - Histórico: a diferença e a lista das redes.
  - Sem análise, os botões ficam desligados com "analise a rede primeiro".
- **Berry:** `lan.portas()`, `lan.qualidade()`, `lan.qualidade_resultado()`
  e `lan.historico()`; os campos novos entram nos maps.
- **Console:** `lan portas [sim]`, `lan qualidade` e `lan historico`; a
  lista ganha uma coluna de portas e o detalhe.

## Riscos e fora
- **Alarme de TI:** só as portas assustam (botão próprio, confirmação, 20
  conexões por segundo no máximo, 60 s entre varreduras).
- **Respostas perdidas:** SSDP e mDNS podem perder respostas (a fila tem 6
  pacotes). É aceitável.
- **Dados de estranhos:** XML e banner vêm de aparelhos desconhecidos;
  ficam com limites de tamanho e de tempo, e na PSRAM.
- **Flash:** ~55–65 KB a mais (a berry fica com ~8% livre); medir depois de
  T1 e no fim.
- **Fora:** upload, portas UDP, sistema operacional, vulnerabilidades (fora
  o aviso do telnet), SNMP, escuta passiva, análise periódica, IPv6, 5 GHz e
  histórico além do `_anterior`.

## Tarefas
- **T1** esqueleto (sozinha).
- **T2** parser DNS compartilhado.
- **Em paralelo:**
  - T3 portas + banner (`tab5_lan_portas.cpp`, `tab5_lan_http.cpp`);
  - T4 serviços (`tab5_lan_servicos.cpp`);
  - T5 qualidade (`tab5_rede.cpp` ping, `console_rede.cpp`,
    `tab5_lan_qualidade.cpp`);
  - T6 histórico (`tab5_lan_historico.cpp` + relatório + aviso);
  - T7 regras de tipo;
  - T8 web, T9 app, T10 Berry + console.
- **T11** fechamento (traduções, docs, compilar_tudo, teste).
- Compilar: uma compilação por vez (a pasta de build é a mesma).

## Estado da fase 2 (17/11/2026)
- Feita e testada no aparelho (berry), na rede 2PP_2G:
  - análise: 26 s, 15 aparelhos; SSDP 4 respostas; mDNS ipp, printer e
    workstation;
  - portas: 30 s, e duas Intelbras viraram câmera (554 e 37777);
  - qualidade: 21 s (gateway 34 ms, 1.1.1.1 31 ms, DNS 5 ms, 10 saltos,
    1,8 Mbit/s);
  - histórico: na 2ª análise, 1 novo e 1 sumido;
  - cancelar: portas em ~1,6 s, qualidade em ~3 s (o TLS só confere entre
    leituras).
- Consertado depois do teste: o motivo de um pedido recusado vai para
  `recusa` (não suja o `erro` da ação), e a pilha passou para 10 KB.
- Em aberto:
  - conferir o app com o dedo;
  - o aviso de aparelho novo ainda não apareceu (o único novo era MAC
    privado sem nome, que de propósito não avisa).
