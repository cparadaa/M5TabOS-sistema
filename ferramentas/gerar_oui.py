#!/usr/bin/env python3
"""Gera main/services/tab5_lan_oui_dados.cpp: a tabela de fabricantes (OUI).

Entrada: terceiros/ieee/oui.csv (IEEE, dado publico) e ferramentas/oui_marcas.txt
(as marcas que entram; formato explicado nele). Saida: um vetor ordenado de
uint32 (oui << 8 | indice da marca) e a tabela de nomes. So as marcas da lista
entram, para o dado caber em ~100 KB na flash.

Uso:  python3 ferramentas/gerar_oui.py
"""
import csv
import os
import sys

RAIZ = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSV = os.path.join(RAIZ, "..", "terceiros", "ieee", "oui.csv")
MARCAS = os.path.join(RAIZ, "ferramentas", "oui_marcas.txt")
SAIDA = os.path.join(RAIZ, "main", "services", "tab5_lan_oui_dados.cpp")
LIMITE_BYTES = 100 * 1024


def ler_marcas():
    """Lista de (nome, [(padrao, comeca_com)]), na ordem do arquivo."""
    marcas = []
    with open(MARCAS, encoding="utf-8") as f:
        for linha in f:
            linha = linha.strip()
            if not linha or linha.startswith("#"):
                continue
            nome, _, padroes = linha.partition("=")
            lista = []
            for p in padroes.split(";"):
                p = p.strip().lower()
                if p.startswith("^"):
                    lista.append((p[1:], True))
                elif p:
                    lista.append((p, False))
            marcas.append((nome.strip(), lista))
    return marcas


def marca_de(org, marcas):
    """Indice da primeira marca cujo padrao casa com a organizacao, ou -1."""
    org = org.lower()
    for i, (_, padroes) in enumerate(marcas):
        for p, comeca in padroes:
            if (org.startswith(p) if comeca else p in org):
                return i
    return -1


def main():
    marcas = ler_marcas()
    if len(marcas) > 255:
        sys.exit("mais de 255 marcas: o indice nao cabe em 8 bits")
    entradas = []
    usadas = [0] * len(marcas)
    with open(CSV, encoding="utf-8", newline="") as f:
        for linha in csv.reader(f):
            if len(linha) < 3 or linha[0] != "MA-L":
                continue
            i = marca_de(linha[2], marcas)
            if i < 0:
                continue
            entradas.append((int(linha[1], 16) << 8) | i)
            usadas[i] += 1
    entradas.sort()
    for (nome, _), n in zip(marcas, usadas):
        if n == 0:
            print("aviso: marca sem nenhum OUI:", nome, file=sys.stderr)

    with open(SAIDA, "w", encoding="utf-8") as f:
        f.write("// GERADO por ferramentas/gerar_oui.py - NAO EDITE A MAO.\n")
        f.write("// Fonte: IEEE oui.csv (terceiros/ieee) + ferramentas/oui_marcas.txt.\n")
        f.write('#include "tab5_lan_oui_interno.hpp"\n\n')
        f.write("const char* const k_oui_marcas[] = {\n")
        for nome, _ in marcas:
            f.write('  "%s",\n' % nome.replace('"', '\\"'))
        f.write("};\n")
        f.write("const int k_oui_marcas_n = %d;\n\n" % len(marcas))
        f.write("// Cada item: (OUI << 8) | indice da marca. Ordenado: busca binaria.\n")
        f.write("const uint32_t k_oui_tabela[] = {\n")
        for k in range(0, len(entradas), 8):
            f.write("  " + ", ".join("0x%08X" % e for e in entradas[k:k + 8]) + ",\n")
        f.write("};\n")
        f.write("const int k_oui_tabela_n = %d;\n" % len(entradas))

    bytes_dado = len(entradas) * 4 + sum(len(n) + 9 for n, _ in marcas)
    print("marcas: %d, OUIs: %d, dado na flash: ~%d bytes (%.1f KB)"
          % (len(marcas), len(entradas), bytes_dado, bytes_dado / 1024))
    if bytes_dado > LIMITE_BYTES:
        sys.exit("passou de 100 KB: tire marcas")


if __name__ == "__main__":
    main()
