// A ANALISE DA REDE NO NAVEGADOR - as rotas do servidor web (tab5_web) para
// ver o resultado do servico tab5_lan no celular ou PC: resumo, redes em
// volta, aparelhos e topologia. A pagina (tab5_lan_web.html, na flash)
// pergunta /api/estado a cada 1 s e pede o relatorio quando a versao muda.
//
// So interface sobre o servico tab5_lan: analisar, cancelar e o JSON do
// relatorio sao dele (o mesmo serializador do cartao e do console).
//
// As rotas, em http://<ip>/rede/ (POST precisa do cabecalho X-Tab5):
//   GET  /                 a pagina
//   GET  /api/estado       {"fase","pct","etapa","etapa_id","duracao_ms","n","erro","rodando","versao","parcial","isolamento",
//                          "modo","n_novos","n_sumidos","n_mudou_ip","tem_analise","tem_portas","tem_qualidade"}
//   GET  /api/relatorio    o relatorio inteiro (JSON de tab5_lan_relatorio), em pedacos;
//                          ?baixar=1 manda como arquivo rede_<id>.json;
//                          sem analise ainda: {"vazio":true}
//   POST /api/analisar     {"ok":true|false,"erro"}
//   POST /api/cancelar     {"ok":true}
//   POST /api/portas       {"ok","erro"}  verifica as portas (a pagina pede confirmacao antes)
//   POST /api/qualidade    {"ok","erro"}  ping, DNS, traceroute e velocidade (~20 MB)
//   GET  /api/arquivos     {"lido","arquivos":[{"id","ssid","quando","n","novos","sumidos"}]}
//   POST /api/apagar?id=   {"ok","erro"}  apaga a analise guardada (id = 12 hex)
#pragma once

// Abre a parte da Rede no servidor (/rede/). Da tarefa de interface.
// Devolve o que tab5_web_abrir devolve: true = a pagina esta no ar; false = sem
// Wi-Fi, sem vaga ou httpd parado (tambem registra no log).
bool tab5_lan_web_ligar(void);
