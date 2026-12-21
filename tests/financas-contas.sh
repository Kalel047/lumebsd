#!/bin/sh
# Confere as contas das Finanças do LumeBSD (lume-financas) contra valores
# conhecidos: os livros de matemática financeira, a Calculadora do Cidadão
# do Banco Central (o IPCA de 2020 fechou em 4,52%) e uma regressão
# conferida no numpy/scipy. Sem rede: o IPCA vem de uma pasta de teste.
#   sh tests/financas-contas.sh [CAMINHO/DO/lume-financas]
F=${1:-/usr/bin/lume-financas}
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
falhas=0
confere() {	# confere "descrição" "texto esperado" comando...
	d=$1 e=$2
	shift 2
	if "$@" 2>&1 | grep -qF -- "$e"; then
		echo "ok    $d"
	else
		echo "FALHA $d (esperava: $e)"
		"$@" 2>&1 | sed 's/^/      /'
		falhas=$((falhas + 1))
	fi
}

confere "Price: 100 mil a 1% em 12 meses" "primeira parcela  R\$ 8.884,88" "$F" --price 100000 1 12
confere "Price: juros totais" "total de juros    R\$ 6.618,55" "$F" --price 100000 1 12
confere "SAC: primeira parcela" "primeira parcela  R\$ 11.200,00" "$F" --sac 120000 1 12
confere "SAC: juros totais" "total de juros    R\$ 7.800,00" "$F" --sac 120000 1 12
confere "VPL a 10%" "VPL                R\$ 78,82" "$F" --projeto 10 -1000 500 400 300 100
confere "TIR" "TIR                14,49%" "$F" --projeto 10 -1000 500 400 300 100
confere "TIRM" "TIRM               12,11%" "$F" --projeto 10 -1000 500 400 300 100
confere "payback simples" "payback simples    2,33" "$F" --projeto 10 -1000 500 400 300 100
confere "duas TIRs" "TIR                10,00%, 20,00%" "$F" --projeto 10 -1000 2300 -1320
confere "fluxo que termina negativo não se paga" "payback simples    —" "$F" --projeto 10 -1000 3000 -2500
confere "1% ao mês ao ano" "= 12,6825% ao ano" "$F" --taxa 1 mes ano
confere "números em português" "= 12,6825% ao ano" "$F" --taxa 1,0 mes ano

cat > "$T/433.json" <<'J'
[{"data":"01/01/2020","valor":"0.21"},{"data":"01/02/2020","valor":"0.25"},{"data":"01/03/2020","valor":"0.07"},{"data":"01/04/2020","valor":"-0.31"},{"data":"01/05/2020","valor":"-0.38"},{"data":"01/06/2020","valor":"0.26"},{"data":"01/07/2020","valor":"0.36"},{"data":"01/08/2020","valor":"0.24"},{"data":"01/09/2020","valor":"0.64"},{"data":"01/10/2020","valor":"0.86"},{"data":"01/11/2020","valor":"0.89"},{"data":"01/12/2020","valor":"1.35"}]
J
confere "IPCA de 2020" "variação           4,52%" env LUME_FINANCAS_SGS="$T" "$F" --corrigir ipca 1000 01/2020 12/2020
confere "IPCA ainda não divulgado" "ainda não foi divulgado" env LUME_FINANCAS_SGS="$T" "$F" --corrigir ipca 1000 01/2020 02/2021

# y = 2 + 3x1 − x2 (exato, menos a última linha): os coeficientes e um
# ajuste perfeito; a linha com um buraco fica de fora.
printf 'y;x1;x2\n4;1;1\n6;2;2\n12;3;-1\n13;4;1\n18,5;5;-1,5\n9;;2\n' > "$T/d.csv"
confere "regressão: constante" "const               2,0000" "$F" --regressao "$T/d.csv" y x1 x2
confere "regressão: x1" "x1                  3,0000" "$F" --regressao "$T/d.csv" y x1 x2
confere "regressão: linha incompleta" "1 linha incompleta ficou de fora" "$F" --regressao "$T/d.csv" y x1 x2

# Quanto guardar por mês para uma meta (conferido no Python).
confere "meta: 10 mil em 12 meses a 10% a.a." "guardar R\$ 797,41 por mês" "$F" --meta 10000 12 10
confere "meta: já tendo 5 mil" "guardar R\$ 865,35 por mês" "$F" --meta 30000 24 13,65 5000

# O orçamento guardado do mês (num HOME de teste).
mkdir -p "$T/casa/.local/share/lume-financas/orcamento"
cat > "$T/casa/.local/share/lume-financas/orcamento/2026-11.json" <<'J'
{"mes":"2026-11","itens":[
{"grupo":"renda","categoria":"Salário","previsto":5000,"realizado":5000},
{"grupo":"essencial","categoria":"Moradia","previsto":1500,"realizado":1500},
{"grupo":"essencial","categoria":"Mercado","previsto":800,"realizado":900},
{"grupo":"estilo","categoria":"Lazer","previsto":700,"realizado":500},
{"grupo":"futuro","categoria":"Investimentos","previsto":1000,"realizado":1000}
]}
J
confere "orçamento: sobra realizada" "Sobram R\$ 1.100,00 (22,0% da renda)." env HOME="$T/casa" "$F" --orcamento 2026-11
confere "orçamento: dentro do 50/30/20" "Dentro da regra 50/30/20" env HOME="$T/casa" "$F" --orcamento 2026-11
confere "orçamento: mês sem nada" "não há orçamento de out/2026" env HOME="$T/casa" "$F" --orcamento 2026-10

# O replicante (lume-mesa): os indicadores do dia na área de trabalho, sem
# rede (a mesa escrita à mão, como o lume-mesa --por escreve).
printf '[{"data":"06/11/2026","valor":"15.00"}]' > "$T/432.json"
printf '[{"data":"01/10/2026","valor":"4.68"}]' > "$T/13522.json"
printf '[{"data":"20/11/2026","valor":"14.90"}]' > "$T/4389.json"
printf '[{"data":"21/11/2026","valor":"5.3412"}]' > "$T/1.json"
printf '[r1]\napp=lume-financas\ndados=indicadores\n' > "$T/mesa"
confere "replicante: a Selic" "Selic (meta)  15,00%  06/11/2026" env LUME_MESA="$T/mesa" LUME_FINANCAS_SGS="$T" QT_QPA_PLATFORM=offscreen "$F" --replicante r1 --foto "$T/r1.png"
confere "replicante: o dólar" "Dólar (PTAX)  R\$ 5,34" env LUME_MESA="$T/mesa" LUME_FINANCAS_SGS="$T" QT_QPA_PLATFORM=offscreen "$F" --replicante r1 --foto "$T/r1.png"

# Investimentos: R$ 10 mil por um ano (252 dias úteis), CDI de 10%, IPCA de
# 4%, poupança de 0,6% ao mês. O CDB rende o CDI (1.000) e paga 17,5% de IR
# (175); a LCI a 90% do CDI é isenta; o Prefixado de 12% paga o IR de 210 e
# 20 de custódia (0,20% de 10 mil); a poupança faz 12 aniversários.
I="10000 365 10 4 0,6"
confere "investimento: o IR de um ano" "IR de 17,5%" "$F" --investimento $I
confere "investimento: CDB 100% do CDI" "CDB 100% do CDI                11.000,00      175,00      0,00     10.825,00" "$F" --investimento $I
confere "investimento: a LCI isenta" "LCI/LCA 90% do CDI             10.895,67        0,00      0,00     10.895,67" "$F" --investimento $I
confere "investimento: a poupança" "Poupança                       10.744,24" "$F" --investimento $I
confere "investimento: a custódia do Tesouro" "Tesouro Prefixado 12,00%       11.200,00      210,00     20,00     10.970,00" "$F" --investimento $I
confere "investimento: o IPCA+" "Tesouro IPCA+ 6,00%            11.024,00      179,20     20,00     10.824,80" "$F" --investimento $I
# 20 dias: IOF de 33% do rendimento, IR de 22,5% sobre o resto.
confere "investimento: o IOF antes de 30 dias" "IOF de 33% do rendimento" "$F" --investimento 10000 20 10 4 0,6
confere "investimento: CDB com IOF" "CDB 100% do CDI                10.053,09       25,52" "$F" --investimento 10000 20 10 4 0,6
confere "investimento: mais de dois anos, 15%" "IR de 15,0%" "$F" --investimento 10000 800 10 4 0,6

[ $falhas -eq 0 ] && echo "tudo certo" || echo "$falhas falha(s)"
exit $falhas
