# nome: Radio
# cor: 0x2E5E
# periodo: 500
#
# UM RADIO ONLINE EM BERRY - so a interface. Quem busca, conecta, decodifica e
# toca (com o app fechado) e o servico 'webradio' do sistema. O script pede e
# mostra o estado.
#
# Copie para /sdcard/apps/Berry/ e reinicie. Precisa de Wi-Fi.

var FUNDO = tela.cor(28, 32, 36)
var LINHA = 44
var TOPO = 90
var versao = -1     # a ultima versao vista: so le a busca de novo quando muda
var lista = []      # as estacoes da busca

def abrir()
  webradio.buscar("top", "")
end

def desenhar(tudo)
  var v = webradio.versao()
  if v != versao
    versao = v
    var r = webradio.resultados()
    lista = r["fase"] == "pronto" ? r["lista"] : []
  end
  tela.limpar(FUNDO)
  var e = webradio.estado()
  tela.texto(e["fase"] + "  " + e["nome"], 20, 20, 2.6, tela.BRANCO, tela.ESQUERDA)
  for i: 0 .. size(lista) - 1
    tela.texto(tela.cortar(lista[i]["nome"], tela.largura() - 40, 2.4), 20, TOPO + i * LINHA, 2.4, tela.CINZA_CLARO, tela.ESQUERDA)
  end
end

def tocar(x, y)
  # um toque numa linha da lista toca a estacao; acima dela, para.
  var i = (y - TOPO) / LINHA
  if y >= TOPO && i < size(lista) webradio.tocar_estacao(lista[i]) else webradio.parar() end
end
