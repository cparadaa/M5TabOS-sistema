# Análise da parte web — 24/11/2026

Leitura do código (sem medir no aparelho). Bytes são estimativas a partir dos formatos.
Conferidos à mão: rádio (lista a cada 2 s), prazo das partes, WebSocket segurando a
parte, recurso REDE sem sono leve, aviso por pedido, LAN a cada 1 s.

## Resumo

O que mais pesa: **uma aba esquecida mantém o Tab5 acordado sem prazo**. Qualquer
pedido renova o prazo da parte (`tab5_web.cpp:174`), uma WebSocket aberta impede o
fechamento (`:376`) e, com o servidor ligado, `RECURSO_REDE` proíbe o sono leve
(`kernel/recursos.cpp:27`). Depois disso, o Rádio reenvia a lista inteira de
favoritas a cada 2 s.

## Achados (prioridade)

### Alto
1. **Rádio**: `api/favoritas` (até ~30 KB, malloc de ~78 KB na PSRAM) ou
   `api/resultados` a cada 2 s, sem versão (`tab5_webradio_web.html:348`).
   → expor `favoritas_versao`/`catalogo_versao` no `api/estado` e pedir a lista só
   quando mudar.
2. **Prazo e sono**: aba aberta (mesmo escondida) = parte nunca fecha = sem sono
   leve. → renovar o prazo só com uso real (POST ou sinal "visível" da página) e não
   contar WebSocket ociosa como uso.
3. **Polls com a aba escondida**: Rádio, Mesh, LAN e a sonda do Berry não conferem
   `document.hidden` (o portal e o terminal conferem). → parar escondido e pedir na
   hora ao voltar.
4. **Iframes do portal**: o app escondido no portal continua vivo, e a câmera continua
   em streaming invisível (`tab5_web_portal.html:209-217`). → o portal avisa os
   iframes (postMessage pausa/volta) ou descarrega o iframe ao sair.
5. **Mesh**: `api/msgs` relê o histórico no cartão (até 80 msgs, ~25–40 KB) a cada
   mudança do contador GLOBAL de mensagens, mesmo que a mensagem nova seja de outra
   conversa (`tab5_mesh_web.html:410`). → versão por conversa ou `desde=`.

### Médio
6. **Berry fantasma com aba escondida**: o Tab5 não dorme e manda quadros a ninguém.
   → pausar no `visibilitychange`.
7. **Cada pedido acorda a interface** (`sistema_avisar(AVISO_WEB)`, `tab5_web.cpp:302,
   329`) e Terminal, Mesh e Editor redesenham. → avisar só quando o "quem está
   conectado" mudar.
8. **HTML sem gzip e com `no-store`**: 6–39 KB baixados a cada abertura. → `.html.gz`
   na flash (como o xterm) e cache pela versão do firmware.
9. **LAN**: `api/estado` a cada 1 s mesmo parada. → 1 s só durante a análise; parada,
   5–10 s.
10. **Espelho do Berry**: manda quadro igual ao anterior. → pular quando o hash do
    quadro não mudou.
11. **WebSocket dentro de 6 sockets com purga LRU**: pode derrubar a WS. → mais
    sockets ou vagas reservadas.

### Baixo
12. Um chunk por item (Mesh, Rádio). → juntar em ~1400 B como o LAN.
13. `setInterval` com função async sem guarda (Rádio, LAN). → `setTimeout`
    encadeado.
14. Câmera: laço duplicado possível depois de pausa ou visibilidade. → flag.
15. Salvamento automático do Berry a cada 2 s de pausa grava até 32 KB no cartão. →
    5–10 s.
16. Terminal: WebSocket aberta sem SSH. → abrir só com sessão SSH.

## Não encontrado
ETag/304; log por pedido; tarefa por pedido; varredura do cartão em poll periódico.

## Corrigido (24/11, noite)
Todos os altos (1–5) e os médios 6, 7, 8 (só cache por ETag/304, sem gzip), 9 e 10; dos
baixos, 13, 14, 15 e parte do 16 (o WS do terminal fecha depois de 30 s escondido e
manda "vivo"). Ficaram de fora: gzip das páginas, 11 (sockets: precisa subir
`CONFIG_LWIP_MAX_SOCKETS`; a sugestão é 20, com `max_open_sockets=9`) e 12 (chunks).
