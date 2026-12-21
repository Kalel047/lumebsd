// SPDX-License-Identifier: BSD-2-Clause
//
// carteira.h - as contas da carteira: as operações (compras, vendas e
// proventos), o preço médio, o resultado das vendas, o imposto do mês das
// ações da B3 e a evolução do patrimônio contra o Ibovespa. Sem janela: a
// tela CART e a linha de comando (--carteira, --importar) usam as mesmas.
//
// As regras do imposto (pessoa física, operações comuns, não day trade):
//   - o preço médio soma as compras com os custos; a venda não muda o
//     preço médio, e o resultado é o que entrou (menos os custos) menos o
//     preço médio vezes a quantidade vendida;
//   - ações da B3 (os códigos que terminam em 3, 4, 5 ou 6): isentas no mês
//     em que as vendas somam até R$ 20 mil; acima disso, 15% do lucro do
//     mês, depois de descontar o prejuízo dos meses anteriores (o prejuízo
//     de um mês isento também fica para depois); o DARF é o código 6015,
//     até o último dia útil do mês seguinte;
//   - os outros (fundos imobiliários, ETFs, units, BDRs, ativos de fora):
//     só o resultado, com o aviso de que as regras são outras;
//   - compra e venda do mesmo ativo no mesmo dia é day trade (20%, sem
//     isenção): só o aviso.

#pragma once

#include "dados.h"

namespace carteira {

enum Tipo { COMPRA, VENDA, PROVENTO };

struct Operacao {
	QDate data;
	QString ativo;
	Tipo tipo = COMPRA;
	double qtd = 0, preco = 0, custos = 0;
	double valor() const { return tipo == PROVENTO && qtd <= 0 ? preco : qtd * preco; }
};

static QString
nomeTipo(Tipo t)
{
	return t == COMPRA ? QStringLiteral("compra") : t == VENDA ? QStringLiteral("venda") : QStringLiteral("provento");
}

// Do jeito que se escreve: compra, c, venda, v, dividendo, JCP, rendimento...
static bool
lerTipo(QString t, Tipo *r)
{
	t = t.trimmed().toLower();
	if (t == "compra" || t == "c" || t == "credito" || t == "crédito")
		*r = COMPRA;
	else if (t == "venda" || t == "v" || t == "debito" || t == "débito")
		*r = VENDA;
	else if (t.startsWith("provento") || t.startsWith("dividendo") || t.contains("jcp") || t.startsWith("juros sobre") ||
	    t.startsWith("rendimento"))
		*r = PROVENTO;
	else
		return false;
	return true;
}

// O código sem o "F" do mercado fracionário (PETR4F é PETR4).
static QString
codigo(QString a)
{
	a = a.trimmed().toUpper();
	static const QRegularExpression fracionario(QStringLiteral("^([A-Z]{4}[0-9]{1,2})F$"));
	const auto m = fracionario.match(a);
	return m.hasMatch() ? m.captured(1) : a;
}

// As ações da B3 (ON, PN, PNA, PNB...), as da regra dos R$ 20 mil.
static bool
acaoB3(const QString &a)
{
	static const QRegularExpression r(QStringLiteral("^[A-Z]{4}[3-6]$"));
	return r.match(a).hasMatch();
}

struct Posicao {
	QString ativo;
	double qtd = 0, custo = 0, realizado = 0, proventos = 0, comprado = 0, vendido = 0;
	double pm() const { return qtd > 1e-9 ? custo / qtd : NAO; }
};

struct Mes {
	QDate mes;			// o dia 1
	double vendasAcoes = 0, resultadoAcoes = 0;
	double resultadoOutros = 0;
	bool isento = false;
	double compensado = 0;		// o prejuízo de antes descontado
	double base = 0, imposto = 0;
	double prejuizoDepois = 0;	// o que fica para os próximos meses
	QStringList dayTrade, outros;
};

struct Resultado {
	QMap<QString, Posicao> posicoes;
	QVector<Mes> meses;
	QStringList avisos;
	double realizado = 0, proventos = 0;
};

// A ordem: a data; no mesmo dia, as compras antes das vendas.
static QVector<Operacao>
ordenar(QVector<Operacao> ops)
{
	std::stable_sort(ops.begin(), ops.end(), [](const Operacao &a, const Operacao &b) {
		if (a.data != b.data)
			return a.data < b.data;
		return int(a.tipo) < int(b.tipo);
	});
	return ops;
}

static Resultado
apurar(const QVector<Operacao> &entrada)
{
	Resultado r;
	const QVector<Operacao> ops = ordenar(entrada);
	QMap<QDate, Mes> meses;
	QSet<QString> compradoNoDia;
	for (const Operacao &o : ops) {
		const QString a = codigo(o.ativo);
		Posicao &p = r.posicoes[a];
		p.ativo = a;
		const QString chaveDia = a + o.data.toString(Qt::ISODate);
		if (o.tipo == COMPRA) {
			p.qtd += o.qtd;
			p.custo += o.qtd * o.preco + o.custos;
			p.comprado += o.qtd * o.preco + o.custos;
			compradoNoDia.insert(chaveDia);
			continue;
		}
		if (o.tipo == PROVENTO) {
			p.proventos += o.valor();
			r.proventos += o.valor();
			continue;
		}
		double q = o.qtd;
		if (q > p.qtd + 1e-9) {
			r.avisos << QStringLiteral("%1: venda de %2 em %3 com só %4 na carteira (conta como %4)")
			    .arg(a, num(o.qtd, 0), o.data.toString("dd/MM/yyyy"), num(p.qtd, 0));
			q = p.qtd;
		}
		if (q <= 0)
			continue;
		const double pm = p.pm();
		const double resultado = q * o.preco - o.custos - q * pm;
		p.custo -= q * pm;
		p.qtd -= q;
		if (p.qtd < 1e-9) {
			p.qtd = 0;
			p.custo = 0;
		}
		p.realizado += resultado;
		p.vendido += q * o.preco - o.custos;
		r.realizado += resultado;
		Mes &m = meses[QDate(o.data.year(), o.data.month(), 1)];
		m.mes = QDate(o.data.year(), o.data.month(), 1);
		if (compradoNoDia.contains(chaveDia) && !m.dayTrade.contains(a))
			m.dayTrade << a;
		if (acaoB3(a)) {
			m.vendasAcoes += q * o.preco;
			m.resultadoAcoes += resultado;
		} else {
			m.resultadoOutros += resultado;
			if (!m.outros.contains(a))
				m.outros << a;
		}
	}
	// O imposto, mês a mês, com o prejuízo que vem de antes.
	double prejuizo = 0;
	for (auto it = meses.begin(); it != meses.end(); ++it) {
		Mes m = it.value();
		if (m.resultadoAcoes < 0) {
			prejuizo += -m.resultadoAcoes;
		} else if (m.vendasAcoes <= 20000) {
			m.isento = m.resultadoAcoes > 0;
		} else {
			m.compensado = std::min(prejuizo, m.resultadoAcoes);
			prejuizo -= m.compensado;
			m.base = m.resultadoAcoes - m.compensado;
			m.imposto = m.base * 0.15;
		}
		m.prejuizoDepois = prejuizo;
		r.meses << m;
	}
	return r;
}

// --- O arquivo e a importação ------------------------------------------------

static QString
arquivoOperacoes()
{
	return pastaDados() + QStringLiteral("/operacoes.json");
}

static QVector<Operacao>
lerOperacoes(const QString &arq, QString *erro = nullptr)
{
	QVector<Operacao> r;
	QFile f(arq);
	if (!f.open(QIODevice::ReadOnly)) {
		if (erro)
			*erro = QStringLiteral("não abri %1").arg(arq);
		return r;
	}
	for (const QJsonValue &v : QJsonDocument::fromJson(f.readAll()).array()) {
		const QJsonObject o = v.toObject();
		Operacao op;
		op.data = QDate::fromString(o.value("data").toString(), Qt::ISODate);
		op.ativo = codigo(o.value("ativo").toString());
		if (!lerTipo(o.value("tipo").toString(), &op.tipo) || !op.data.isValid() || op.ativo.isEmpty())
			continue;
		op.qtd = o.value("quantidade").toDouble();
		op.preco = o.value("preco").toDouble();
		op.custos = o.value("custos").toDouble();
		r << op;
	}
	return r;
}

static bool
gravarOperacoes(const QString &arq, const QVector<Operacao> &ops)
{
	QJsonArray a;
	for (const Operacao &o : ordenar(ops)) {
		QJsonObject j;
		j["data"] = o.data.toString(Qt::ISODate);
		j["ativo"] = o.ativo;
		j["tipo"] = nomeTipo(o.tipo);
		j["quantidade"] = o.qtd;
		j["preco"] = o.preco;
		if (o.custos != 0)
			j["custos"] = o.custos;
		a.append(j);
	}
	QDir().mkpath(QFileInfo(arq).path());
	QFile f(arq);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
		return false;
	f.write(QJsonDocument(a).toJson());
	return true;
}

// Um cabeçalho sem acentos, em minúsculas, para achar as colunas.
static QString
simples(QString s)
{
	s = s.normalized(QString::NormalizationForm_D).toLower().trimmed();
	QString r;
	for (const QChar c : s)
		if (c.category() != QChar::Mark_NonSpacing)
			r += c;
	return r.remove('"');
}

static QDate
lerData(const QString &t)
{
	const QString s = t.trimmed().left(10);
	for (const char *f : {"dd/MM/yyyy", "yyyy-MM-dd", "dd-MM-yyyy", "dd/MM/yy"}) {
		QDate d = QDate::fromString(s, QString::fromLatin1(f));
		if (d.isValid()) {
			if (d.year() < 1970)
				d = d.addYears(100);
			return d;
		}
	}
	return {};
}

// Uma planilha em CSV (separada por ponto e vírgula, vírgula ou tab): as
// colunas data, ativo, tipo, quantidade, preço e custos, com esses nomes ou
// os do extrato de negociação da Área do Investidor da B3 ("Data do
// Negócio", "Tipo de Movimentação", "Código de Negociação", "Quantidade",
// "Preço"). Os números como no Brasil ou com ponto.
static QVector<Operacao>
importarCsv(const QString &texto, QStringList *avisos)
{
	QVector<Operacao> r;
	QStringList linhas = texto.split(QRegularExpression("\r?\n"), Qt::SkipEmptyParts);
	if (linhas.isEmpty())
		return r;
	QString cab = linhas.takeFirst();
	if (cab.startsWith(QChar(0xFEFF)))
		cab.remove(0, 1);
	const QChar sep = cab.count(';') ? QChar(';') : cab.count('\t') ? QChar('\t') : QChar(',');
	const QStringList nomes = partesCsv(cab, sep);
	int cData = -1, cAtivo = -1, cTipo = -1, cQtd = -1, cPreco = -1, cCustos = -1, cValor = -1;
	for (int k = 0; k < nomes.size(); k++) {
		const QString n = simples(nomes[k]);
		if (cData < 0 && n.startsWith("data"))
			cData = k;
		else if (cAtivo < 0 && (n == "ativo" || n.startsWith("codigo") || n == "papel" || n == "ticker"))
			cAtivo = k;
		else if (cTipo < 0 && (n.startsWith("tipo") || n == "operacao" || n == "c/v" || n == "compra/venda"))
			cTipo = k;
		else if (cQtd < 0 && (n.startsWith("quantidade") || n == "qtd" || n == "qtde"))
			cQtd = k;
		else if (cPreco < 0 && (n.startsWith("preco") || n == "cotacao"))
			cPreco = k;
		else if (cCustos < 0 && (n.startsWith("custo") || n.startsWith("taxa") || n.startsWith("corretagem")))
			cCustos = k;
		else if (cValor < 0 && n.startsWith("valor"))
			cValor = k;
	}
	if (cData < 0 || cAtivo < 0 || cTipo < 0 || cQtd < 0 || (cPreco < 0 && cValor < 0)) {
		*avisos << QStringLiteral("faltam colunas: a planilha precisa de data, ativo, tipo, quantidade e preço");
		return r;
	}
	int n = 1;
	for (const QString &l : linhas) {
		n++;
		const QStringList c = partesCsv(l, sep);
		Operacao o;
		o.data = lerData(c.value(cData));
		o.ativo = codigo(c.value(cAtivo));
		bool okQ, okP = false;
		o.qtd = lerNumero(c.value(cQtd).remove("R$"), &okQ);
		if (cPreco >= 0)
			o.preco = lerNumero(c.value(cPreco).remove("R$"), &okP);
		if (!okP && cValor >= 0 && okQ && o.qtd > 0) {
			const double v = lerNumero(c.value(cValor).remove("R$"), &okP);
			o.preco = v / o.qtd;
		}
		if (cCustos >= 0)
			o.custos = lerNumero(c.value(cCustos).remove("R$"));
		if (!std::isfinite(o.custos))
			o.custos = 0;
		if (!o.data.isValid() || o.ativo.isEmpty() || !lerTipo(c.value(cTipo), &o.tipo) || !okQ || !okP) {
			*avisos << QStringLiteral("linha %1 não entendi: %2").arg(n).arg(l.left(80));
			continue;
		}
		o.qtd = std::fabs(o.qtd);
		r << o;
	}
	return r;
}

// --- A evolução: o patrimônio dia a dia, e o mesmo dinheiro no Ibovespa ----

struct Evolucao {
	QVector<qint64> t;
	QVector<double> valor, aplicado, ibov;
};

// O último preço conhecido de uma série até o instante t.
static double
precoEm(const Cotacao &q, qint64 t, int *k)
{
	double ultimo = NAO;
	while (*k < q.t.size() && q.t[*k] <= t) {
		if (std::isfinite(q.c[*k]))
			ultimo = q.c[*k];
		(*k)++;
	}
	if (std::isfinite(ultimo))
		return ultimo;
	for (int j = *k - 1; j >= 0; j--)
		if (std::isfinite(q.c[j]))
			return q.c[j];
	return NAO;
}

// precos: os históricos pelo símbolo (simboloDe); "^BVSP" e "USDBRL=X" e
// "EURBRL=X" para o Ibovespa e o câmbio.
static Evolucao
evoluir(const QVector<Operacao> &entrada, const QMap<QString, Cotacao> &precos)
{
	Evolucao e;
	const QVector<Operacao> ops = ordenar(entrada);
	if (ops.isEmpty())
		return e;
	const Cotacao ibov = precos.value("^BVSP");
	// Os dias: os pregões do Ibovespa (ou do primeiro ativo) desde a
	// primeira operação.
	const qint64 inicio = QDateTime(ops.first().data, QTime(0, 0), Qt::UTC).toSecsSinceEpoch();
	QVector<qint64> dias;
	const Cotacao &base = ibov.ok ? ibov : precos.first();
	for (qint64 t : base.t)
		if (t >= inicio)
			dias << t;
	if (dias.isEmpty())
		return e;
	QMap<QString, double> qtd;
	QMap<QString, int> cursor;
	QMap<QString, double> ultimo;
	int iOp = 0, kIbov = 0, kUsd = 0, kEur = 0;
	double aplicado = 0, cotasIbov = 0;
	const Cotacao usd = precos.value("USDBRL=X"), eur = precos.value("EURBRL=X");
	for (qint64 t : dias) {
		const QDate hoje = QDateTime::fromSecsSinceEpoch(t, Qt::UTC).date();
		const double pIbov = ibov.ok ? precoEm(ibov, t, &kIbov) : NAO;
		const double fxUsd = usd.ok ? precoEm(usd, t, &kUsd) : NAO, fxEur = eur.ok ? precoEm(eur, t, &kEur) : NAO;
		while (iOp < ops.size() && ops[iOp].data <= hoje) {
			const Operacao &o = ops[iOp++];
			const QString a = codigo(o.ativo);
			if (o.tipo == COMPRA) {
				qtd[a] += o.qtd;
				const double c = o.qtd * o.preco + o.custos;
				aplicado += c;
				if (std::isfinite(pIbov) && pIbov > 0)
					cotasIbov += c / pIbov;
			} else if (o.tipo == VENDA) {
				qtd[a] = std::max(0.0, qtd[a] - o.qtd);
				const double v = o.qtd * o.preco - o.custos;
				aplicado -= v;
				if (std::isfinite(pIbov) && pIbov > 0)
					cotasIbov = std::max(0.0, cotasIbov - v / pIbov);
			}
		}
		double valor = 0;
		for (auto it = qtd.begin(); it != qtd.end(); ++it) {
			if (it.value() <= 0)
				continue;
			const QString s = simboloDe(it.key());
			const Cotacao &q = precos[s];
			if (!q.ok)
				continue;
			int &k = cursor[s];
			double p = precoEm(q, t, &k);
			if (!std::isfinite(p))
				p = ultimo.value(s, NAO);
			if (!std::isfinite(p))
				continue;
			ultimo[s] = p;
			const double fx = q.moeda == "USD" ? fxUsd : q.moeda == "EUR" ? fxEur : 1.0;
			if (std::isfinite(fx))
				valor += it.value() * p * fx;
		}
		e.t << t;
		e.valor << valor;
		e.aplicado << aplicado;
		e.ibov << (std::isfinite(pIbov) ? cotasIbov * pIbov : NAO);
	}
	return e;
}

// O período do Yahoo que cobre desde a data.
static QString
periodoDesde(const QDate &d)
{
	const qint64 dias = d.daysTo(QDate::currentDate());
	return dias <= 360 ? QStringLiteral("1y") : dias <= 720 ? QStringLiteral("2y") : dias <= 1800 ? QStringLiteral("5y")
	    : dias <= 3600 ? QStringLiteral("10y") : QStringLiteral("max");
}

} // namespace carteira
