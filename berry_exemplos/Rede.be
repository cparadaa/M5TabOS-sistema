# nome: Rede
# cor: 0x2E5E
# periodo: 500
#
# ANALISE DA REDE EM BERRY - so a interface. Quem varre a rede, descobre os
# nomes e guarda o relatorio e o servico 'lan' do sistema. O script pede a
# analise, mostra a barra de progresso e a lista de aparelhos.
#
# Copie para /sdcard/apps/Berry/ e reinicie. Precisa de Wi-Fi.

var FUNDO = tela.cor(28, 32, 36)
var LINHA = 40
var TOPO = 150
var BOTAO_L = 260
var BOTAO_A = 60

def desenhar(tudo)
  var e = lan.estado()
  tela.limpar(FUNDO)

  # o botao (vira "cancelar" enquanto analisa)
  tela.retangulo(20, 20, BOTAO_L, BOTAO_A, e["rodando"] ? tela.VERMELHO : tela.VERDE, true)
  tela.texto(e["rodando"] ? "cancelar" : "analisar", 20 + BOTAO_L / 2, 34, 2.6, tela.BRANCO, tela.CENTRO)

  # a barra de progresso e o nome da fase
  var bl = tela.largura() - 40
  tela.retangulo(20, 100, bl, 16, tela.CINZA, true)
  tela.retangulo(20, 100, bl * e["pct"] / 100, 16, tela.VERDE, true)
  tela.texto(e["fase"] + "  " + str(e["pct"]) + "%  " + str(e["n"]) + " aparelhos", 20, 122, 2.2, tela.CINZA_CLARO, tela.ESQUERDA)

  # a lista de aparelhos (os que cabem na tela)
  var lista = lan.aparelhos()
  var cabem = (tela.altura() - TOPO) / LINHA
  for i: 0 .. size(lista) - 1
    if i >= cabem break end
    var a = lista[i]
    var nome = a["nome"] != "" ? a["nome"] : a["fabricante"]
    var marca = a["novo"] ? "  NOVO" : ""
    tela.texto(tela.cortar(a["ip"] + "  " + nome + "  (" + a["tipo"] + ")" + marca, tela.largura() - 40, 2.2),
               20, TOPO + i * LINHA, 2.2, tela.BRANCO, tela.ESQUERDA)
  end
end

def tocar(x, y)
  # um toque no botao pede ou cancela a analise
  if x >= 20 && x <= 20 + BOTAO_L && y >= 20 && y <= 20 + BOTAO_A
    if lan.estado()["rodando"] lan.cancelar() else lan.analisar() end
  end
end
