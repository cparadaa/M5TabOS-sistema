// O RADIO ONLINE NO NAVEGADOR - as rotas do servidor web (tab5_web) para
// escolher e controlar a radio pelo celular ou PC: o cartao "Tocando", as
// favoritas e a busca no Radio Browser. A pagina (tab5_webradio_web.html, na
// flash) pergunta /api/estado a cada 2 s.
//
// So interface sobre o servico tab5_webradio: tocar, buscar e favoritar sao
// dele - o mesmo que o app Radio e o console mostram. Nada de rede de radio
// ou de cartao aqui.
//
// As rotas, em http://<ip>/radio/ (POST precisa do cabecalho X-Tab5):
//   GET  /                 a pagina
//   GET  /api/estado       {"ativo","fase","nome","titulo","formato","hz","canais","kbps","anel_pct",
//                           "reconexoes","erro","tem_atual","atual_nome","fav","versao"}
//   GET  /api/favoritas    [{"i","uuid","nome","codec","kbps","pais","tags","tocando"}]
//   GET  /api/busca?tipo=nome|tag|pais|top&termo=...   comeca a busca: {"ok":true|false,"erro"}
//   GET  /api/resultados   {"fase","erro","lista":[{"i","uuid","nome","codec","kbps","pais","tags","fav","tocando"}]}
//   POST /api/tocar?de=fav|res&i=N[&u=uuid]   ou   ?url=http...[&nome=...]
//   POST /api/parar
//   POST /api/pausar
//   POST /api/pular?passo=1|-1
//   POST /api/favoritar?de=fav|res|atual[&i=N&u=uuid]&sim=1|0
// Numeros so inteiros e textos escapados (tab5_web_json_texto): os nomes
// das radios vem da internet.
#pragma once

// Abre a parte da Radio no servidor (/radio/). Da tarefa de interface.
// false = ver tab5_web_abrir.
bool tab5_webradio_web_ligar(void);
