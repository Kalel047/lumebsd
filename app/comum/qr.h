// SPDX-License-Identifier: BSD-2-Clause
//
// LumeBSD: um gerador de código QR (o Model 2 da ISO/IEC 18004), só o modo
// byte, para o cartão do Recado. Sem dependências: o QR sai como uma matriz
// de módulos, e quem usa desenha (veja qrImagem no lume-recado).
//
// O caminho é o da norma: os dados com o cabeçalho do modo byte, o
// preenchimento até a capacidade da versão, os blocos com Reed-Solomon em
// GF(256) (polinômio 0x11D), intercalados; os padrões fixos (localizadores,
// separadores, sincronismo, alinhamento, o módulo escuro), os dados em
// zigue-zague, e a máscara de menor penalidade, com a informação de formato
// (BCH 15,5) e, da versão 7 em diante, a de versão (BCH 18,6).
//
// Conferido contra outro gerador (o "qrcode" do Python), módulo a módulo,
// e lido de volta pelo zbarimg (tests/recado.sh).

#pragma once

#include <QByteArray>
#include <QVector>

#include <cstdint>
#include <cstdlib>

namespace qr {

enum Nivel { L = 0, M = 1 }; // a correção de erros: ~7% e ~15%

class Codigo
{
public:
	int versao = 0, tamanho = 0, mascara = -1;
	bool valido() const { return versao > 0; }
	bool escuro(int x, int y) const { return modulos_[y * tamanho + x]; }

	// O menor QR (versão 1 a 40) que cabe os dados; mascara -1 escolhe a de
	// menor penalidade.
	static Codigo gerar(const QByteArray &dados, Nivel nivel = M, int mascara = -1)
	{
		Codigo q;
		for (int v = 1; v <= 40; v++) {
			const int bitsCont = v <= 9 ? 8 : 16;
			if (4 + bitsCont + dados.size() * 8 <= capacidadeDados(v, nivel) * 8) {
				q.construir(v, nivel, dados, mascara);
				return q;
			}
		}
		return q; // não coube
	}

private:
	static int eccPorBloco(int v, Nivel n)
	{
		static const int8_t t[2][41] = {
			{-1, 7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28,
			 28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
			{-1, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26,
			 26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28},
		};
		return t[n][v];
	}
	static int blocos(int v, Nivel n)
	{
		static const int8_t t[2][41] = {
			{-1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6, 6, 6, 7, 8,
			 8, 9, 9, 10, 12, 12, 12, 13, 14, 15, 16, 17, 18, 19, 19, 20, 21, 22, 24, 25},
			{-1, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16,
			 17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49},
		};
		return t[n][v];
	}
	// Os módulos que sobram para dados e correção, em bits.
	static int modulosCrus(int v)
	{
		int r = (16 * v + 128) * v + 64;
		if (v >= 2) {
			const int na = v / 7 + 2;
			r -= (25 * na - 10) * na - 55;
			if (v >= 7)
				r -= 36;
		}
		return r;
	}
	static int capacidadeDados(int v, Nivel n) { return modulosCrus(v) / 8 - eccPorBloco(v, n) * blocos(v, n); }

	// GF(256) com 0x11D.
	static uint8_t mult(uint8_t a, uint8_t b)
	{
		int z = 0;
		for (int i = 7; i >= 0; i--) {
			z = (z << 1) ^ ((z >> 7) * 0x11D);
			z ^= ((b >> i) & 1) * a;
		}
		return uint8_t(z);
	}
	static QByteArray divisor(int grau)
	{
		QByteArray r(grau, '\0');
		r[grau - 1] = 1;
		uint8_t raiz = 1;
		for (int i = 0; i < grau; i++) {
			for (int j = 0; j < grau; j++) {
				r[j] = char(mult(uint8_t(r[j]), raiz));
				if (j + 1 < grau)
					r[j] = char(uint8_t(r[j]) ^ uint8_t(r[j + 1]));
			}
			raiz = mult(raiz, 0x02);
		}
		return r;
	}
	static QByteArray resto(const QByteArray &dados, const QByteArray &div)
	{
		QByteArray r(div.size(), '\0');
		for (char c : dados) {
			const uint8_t f = uint8_t(c) ^ uint8_t(r[0]);
			r.remove(0, 1);
			r.append('\0');
			for (int i = 0; i < r.size(); i++)
				r[i] = char(uint8_t(r[i]) ^ mult(uint8_t(div[i]), f));
		}
		return r;
	}

	void pos(int x, int y, bool escuro, bool fixo)
	{
		modulos_[y * tamanho + x] = escuro;
		if (fixo)
			fixo_[y * tamanho + x] = true;
	}
	bool fixo(int x, int y) const { return fixo_[y * tamanho + x]; }

	void localizador(int cx, int cy)
	{
		for (int dy = -4; dy <= 4; dy++)
			for (int dx = -4; dx <= 4; dx++) {
				const int x = cx + dx, y = cy + dy, d = std::max(std::abs(dx), std::abs(dy));
				if (x >= 0 && x < tamanho && y >= 0 && y < tamanho)
					pos(x, y, d != 2 && d != 4, true);
			}
	}
	void alinhamento(int cx, int cy)
	{
		for (int dy = -2; dy <= 2; dy++)
			for (int dx = -2; dx <= 2; dx++)
				pos(cx + dx, cy + dy, std::max(std::abs(dx), std::abs(dy)) != 1, true);
	}
	QVector<int> posicoesAlinhamento() const
	{
		if (versao == 1)
			return {};
		const int n = versao / 7 + 2;
		const int passo = versao == 32 ? 26 : (versao * 4 + n * 2 + 1) / (n * 2 - 2) * 2;
		QVector<int> r(n);
		r[0] = 6;
		for (int i = n - 1, p = tamanho - 7; i >= 1; i--, p -= passo)
			r[i] = p;
		return r;
	}
	void formato(Nivel n, int m)
	{
		const int dados = ((n == L ? 1 : 0) << 3) | m;
		int r = dados;
		for (int i = 0; i < 10; i++)
			r = (r << 1) ^ ((r >> 9) * 0x537);
		const int bits = ((dados << 10) | r) ^ 0x5412;
		auto b = [&](int i) { return ((bits >> i) & 1) != 0; };
		for (int i = 0; i <= 5; i++)
			pos(8, i, b(i), true);
		pos(8, 7, b(6), true);
		pos(8, 8, b(7), true);
		pos(7, 8, b(8), true);
		for (int i = 9; i < 15; i++)
			pos(14 - i, 8, b(i), true);
		for (int i = 0; i < 8; i++)
			pos(tamanho - 1 - i, 8, b(i), true);
		for (int i = 8; i < 15; i++)
			pos(8, tamanho - 15 + i, b(i), true);
		pos(8, tamanho - 8, true, true); // o módulo escuro
	}
	void infoVersao()
	{
		if (versao < 7)
			return;
		int r = versao;
		for (int i = 0; i < 12; i++)
			r = (r << 1) ^ ((r >> 11) * 0x1F25);
		const long bits = (long(versao) << 12) | r;
		for (int i = 0; i < 18; i++) {
			const bool e = ((bits >> i) & 1) != 0;
			const int a = tamanho - 11 + i % 3, b = i / 3;
			pos(a, b, e, true);
			pos(b, a, e, true);
		}
	}
	static bool mascarado(int m, int x, int y)
	{
		switch (m) {
		case 0: return (x + y) % 2 == 0;
		case 1: return y % 2 == 0;
		case 2: return x % 3 == 0;
		case 3: return (x + y) % 3 == 0;
		case 4: return (x / 3 + y / 2) % 2 == 0;
		case 5: return x * y % 2 + x * y % 3 == 0;
		case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
		default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
		}
	}
	void aplicarMascara(int m)
	{
		for (int y = 0; y < tamanho; y++)
			for (int x = 0; x < tamanho; x++)
				if (!fixo(x, y) && mascarado(m, x, y))
					modulos_[y * tamanho + x] = !modulos_[y * tamanho + x];
	}
	// A penalidade da norma (regras 1 a 4).
	long penalidade() const
	{
		long p = 0;
		auto e = [&](int x, int y) { return modulos_[y * tamanho + x]; };
		for (int eixo = 0; eixo < 2; eixo++)
			for (int a = 0; a < tamanho; a++) {
				int corrida = 1;
				for (int b = 1; b <= tamanho; b++) {
					const bool fim = b == tamanho;
					const bool atual = fim ? false : (eixo ? e(a, b) : e(b, a));
					const bool antes = eixo ? e(a, b - 1) : e(b - 1, a);
					if (!fim && atual == antes) {
						corrida++;
					} else {
						if (corrida >= 5)
							p += 3 + (corrida - 5);
						corrida = 1;
					}
				}
				// Regra 3: 1:1:3:1:1 com quatro claros de um lado.
				for (int b = 0; b + 11 <= tamanho; b++) {
					static const bool pa[11] = {1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0};
					static const bool pb[11] = {0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1};
					bool ia = true, ib = true;
					for (int k = 0; k < 11; k++) {
						const bool v = eixo ? e(a, b + k) : e(b + k, a);
						ia &= v == pa[k];
						ib &= v == pb[k];
					}
					p += (ia ? 40 : 0) + (ib ? 40 : 0);
				}
			}
		for (int y = 0; y + 1 < tamanho; y++)
			for (int x = 0; x + 1 < tamanho; x++) {
				const bool c = e(x, y);
				if (c == e(x + 1, y) && c == e(x, y + 1) && c == e(x + 1, y + 1))
					p += 3;
			}
		long escuros = 0;
		for (bool b : modulos_)
			escuros += b;
		const long total = long(tamanho) * tamanho;
		const long k = (std::labs(escuros * 20 - total * 10) + total - 1) / total - 1;
		return p + std::max(0L, k) * 10;
	}

	void construir(int v, Nivel n, const QByteArray &dados, int mascaraPedida)
	{
		versao = v;
		tamanho = v * 4 + 17;
		modulos_ = QVector<bool>(tamanho * tamanho, false);
		fixo_ = QVector<bool>(tamanho * tamanho, false);

		// Os bits: o modo byte (0100), a contagem, os dados, o fim e o
		// preenchimento.
		QVector<bool> bits;
		auto por = [&](uint32_t val, int n2) {
			for (int i = n2 - 1; i >= 0; i--)
				bits.append(((val >> i) & 1) != 0);
		};
		por(4, 4);
		por(uint32_t(dados.size()), v <= 9 ? 8 : 16);
		for (char c : dados)
			por(uint8_t(c), 8);
		const int cap = capacidadeDados(v, n) * 8;
		por(0, std::min(4, int(cap - bits.size())));
		por(0, (8 - int(bits.size()) % 8) % 8);
		for (uint8_t pad = 0xEC; bits.size() < cap; pad ^= 0xEC ^ 0x11)
			por(pad, 8);
		QByteArray cw(bits.size() / 8, '\0');
		for (int i = 0; i < bits.size(); i++)
			if (bits[i])
				cw[i >> 3] = char(uint8_t(cw[i >> 3]) | (1 << (7 - (i & 7))));

		// Os blocos e a correção, intercalados.
		const int nb = blocos(v, n), ecc = eccPorBloco(v, n), crus = modulosCrus(v) / 8;
		const int curtos = nb - crus % nb, tamCurto = crus / nb;
		const QByteArray div = divisor(ecc);
		QVector<QByteArray> bl;
		for (int i = 0, k = 0; i < nb; i++) {
			QByteArray d = cw.mid(k, tamCurto - ecc + (i < curtos ? 0 : 1));
			k += d.size();
			const QByteArray r = resto(d, div);
			if (i < curtos)
				d.append('\0'); // o lugar que os curtos não têm
			bl.append(d + r);
		}
		QByteArray final;
		for (int i = 0; i < bl[0].size(); i++)
			for (int j = 0; j < nb; j++)
				if (i != tamCurto - ecc || j >= curtos)
					final.append(bl[j][i]);

		// Os padrões fixos.
		for (int i = 0; i < tamanho; i++) {
			pos(6, i, i % 2 == 0, true);
			pos(i, 6, i % 2 == 0, true);
		}
		localizador(3, 3);
		localizador(tamanho - 4, 3);
		localizador(3, tamanho - 4);
		const QVector<int> al = posicoesAlinhamento();
		for (int i = 0; i < al.size(); i++)
			for (int j = 0; j < al.size(); j++)
				if (!((i == 0 && j == 0) || (i == 0 && j == al.size() - 1) || (i == al.size() - 1 && j == 0)))
					alinhamento(al[i], al[j]);
		formato(n, 0); // reserva o lugar
		infoVersao();

		// Os dados em zigue-zague.
		int i = 0;
		for (int dir = tamanho - 1; dir >= 1; dir -= 2) {
			if (dir == 6)
				dir = 5;
			for (int vert = 0; vert < tamanho; vert++)
				for (int j = 0; j < 2; j++) {
					const int x = dir - j;
					const bool subindo = ((dir + 1) & 2) == 0;
					const int y = subindo ? tamanho - 1 - vert : vert;
					if (!fixo(x, y) && i < final.size() * 8) {
						pos(x, y, ((uint8_t(final[i >> 3]) >> (7 - (i & 7))) & 1) != 0, false);
						i++;
					}
				}
		}

		// A máscara.
		int m = mascaraPedida;
		if (m < 0) {
			long melhor = -1;
			for (int t = 0; t < 8; t++) {
				aplicarMascara(t);
				formato(n, t);
				const long p = penalidade();
				if (melhor < 0 || p < melhor) {
					melhor = p;
					m = t;
				}
				aplicarMascara(t);
			}
		}
		mascara = m;
		aplicarMascara(m);
		formato(n, m);
	}

	QVector<bool> modulos_, fixo_;
};

} // namespace qr
