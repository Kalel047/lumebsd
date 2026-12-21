// SPDX-License-Identifier: BSD-2-Clause
//
// LumeBSD, o Recado: a criptografia e os formatos do mensageiro
// (lume-recado). Só o QtCore e a libcrypto do OpenSSL da base; nenhuma
// criptografia inventada aqui, só as peças padrão (Ed25519, X25519, HKDF
// com SHA-256, ChaCha20-Poly1305) montadas como em protocolos conhecidos.
//
// A identidade de uma pessoa é uma chave Ed25519. O id é o SHA-256 dela; o
// PIN, os 4 primeiros bytes do id em hexadecimal (como o PIN do
// BlackBerry). O PIN só serve para achar e mostrar: quem confere a pessoa é
// o número de segurança (o mesmo nas duas pontas) ou o cartão inteiro.
//
// As mensagens vão em envelopes selados para uma "chave de entrega"
// (X25519) do destinatário, que troca toda semana; as antigas são apagadas
// depois de 90 dias (o sigilo das mensagens antigas, se a máquina for
// roubada depois). Dentro do envelope vai o remetente e a assinatura dele:
// quem carrega o envelope (o correio, os contatos que retransmitem) só vê
// para quem ele vai, o tamanho e até quando vale.
//
//   envelope = "LR" 1 | destino (32) | id da chave (8) | expira (8, s)
//              | efêmera (32) | ChaCha20-Poly1305(conteúdo) | etiqueta (16)
//   conteúdo = remetente (Ed25519, 32) | assinatura (64) | corpo
//   corpo    = tipo (1) | id da mensagem (16) | quando (8, ms)
//              | chave de entrega atual do remetente (104) | dados
//   assinatura = Ed25519("lume-recado msg 1" | cabeçalho (83) | corpo)
//   chave e nonce = HKDF-SHA256(X25519(efêmera, chave de entrega),
//                   sal = destino | id da chave,
//                   info = "lume-recado envelope 1" | efêmera | chave)
//
// As máquinas conversam (na rede local e com o correio) por um canal
// cifrado com troca de chaves efêmeras e as identidades assinadas e
// cifradas (o SIGMA-I, como no TLS 1.3 e no IKEv2): quem escuta a rede não
// vê quem fala com quem.
//
//   C -> S  "LRC1" | efêmera C (32)
//   S -> C  efêmera S (32) | AEAD(k_hs_s, Ed S (32) | assin S (64))
//   C -> S  AEAD(k_hs_c, Ed C (32) | assin C (64))
//   assin S = Ed25519("lume-recado canal S" | efêmera C | efêmera S)
//   assin C = Ed25519("lume-recado canal C" | efêmera C | efêmera S | Ed S)
//   chaves  = HKDF-SHA256(X25519(efêmeras), sal = efêmera C | efêmera S,
//             info = "lume-recado canal 1"): hs_s, hs_c, s->c, c->s
//   quadros = tamanho (4) | AEAD(chave do sentido, nonce = contador)

#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>

#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>

#include <cstdint>
#include <cstring>

namespace recado {

constexpr int VERSAO = 1;
constexpr int CHAVE = 32;
constexpr int ASSINATURA = 64;
constexpr int ETIQUETA = 16;
constexpr int ID_MSG = 16;
constexpr int CABECALHO = 3 + 32 + 8 + 8 + 32; // 83
constexpr int ENTREGA = 32 + 8 + 64;          // a chave de entrega assinada
constexpr int MAX_ENVELOPE = 64 * 1024;
constexpr int MAX_TEXTO = 16 * 1024;
constexpr int MAX_QUADRO = 256 * 1024;
constexpr qint64 VALIDADE = 14 * 24 * 3600;     // um envelope vale 14 dias
constexpr qint64 TROCA_CHAVE = 7 * 24 * 3600;   // a chave de entrega troca
constexpr qint64 GUARDA_CHAVE = 90 * 24 * 3600; // e a velha some depois disto

enum Tipo : uint8_t {
	TEXTO = 1,       // dados: o texto (UTF-8)
	ENTREGUE = 2,    // dados: os ids das mensagens que chegaram (16 cada)
	PERFIL = 3,      // dados: o cartão de quem manda (nome, correio)
	ARQUIVO = 4,     // dados: um pedaço de um arquivo (veja Pedaco)
	GRUPO = 5,       // dados: quem está num grupo (veja InfoGrupo); só do administrador
	GRUPO_TEXTO = 6, // dados: o grupo (16) | o texto
	GRUPO_SAIR = 7,  // dados: o grupo (16): quem manda saiu
};

// Os arquivos vão em pedaços, cada um no seu envelope (até 20 MB).
constexpr int PEDACO = 48 * 1024;
constexpr qint64 MAX_ARQUIVO = 20LL * 1024 * 1024;
constexpr int MAX_MEMBROS = 50;

inline QByteArray aleatorio(int n)
{
	QByteArray b(n, '\0');
	if (RAND_bytes(reinterpret_cast<unsigned char *>(b.data()), n) != 1)
		qFatal("lume-recado: sem números aleatórios");
	return b;
}

inline const unsigned char *u(const QByteArray &b)
{
	return reinterpret_cast<const unsigned char *>(b.constData());
}

inline QByteArray sha256(const QByteArray &d)
{
	unsigned char h[32];
	unsigned n = 0;
	EVP_Digest(d.constData(), size_t(d.size()), h, &n, EVP_sha256(), nullptr);
	return QByteArray(reinterpret_cast<char *>(h), 32);
}

inline QByteArray u64(quint64 v)
{
	QByteArray b(8, '\0');
	for (int i = 7; i >= 0; i--, v >>= 8)
		b[i] = char(v & 0xff);
	return b;
}

inline quint64 le64(const QByteArray &b, int p)
{
	quint64 v = 0;
	for (int i = 0; i < 8; i++)
		v = (v << 8) | quint8(b[p + i]);
	return v;
}

// Compara sem vazar pelo tempo onde difere.
inline bool iguais(const QByteArray &a, const QByteArray &b)
{
	if (a.size() != b.size())
		return false;
	unsigned char d = 0;
	for (int i = 0; i < a.size(); i++)
		d |= quint8(a[i]) ^ quint8(b[i]);
	return d == 0;
}

// --- as chaves -------------------------------------------------------------

struct Par {
	QByteArray secreta, publica; // 32 bytes cada (o formato cru do RFC 8032/7748)
	bool valido() const { return secreta.size() == 32 && publica.size() == 32; }
};

inline Par gerar(int tipo)
{
	Par p;
	EVP_PKEY *k = nullptr;
	EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_id(tipo, nullptr);
	if (c && EVP_PKEY_keygen_init(c) == 1 && EVP_PKEY_keygen(c, &k) == 1) {
		size_t n = 32;
		p.secreta.resize(32);
		p.publica.resize(32);
		EVP_PKEY_get_raw_private_key(k, reinterpret_cast<unsigned char *>(p.secreta.data()), &n);
		n = 32;
		EVP_PKEY_get_raw_public_key(k, reinterpret_cast<unsigned char *>(p.publica.data()), &n);
	}
	EVP_PKEY_free(k);
	EVP_PKEY_CTX_free(c);
	if (!p.valido())
		qFatal("lume-recado: não gerou a chave");
	return p;
}

inline Par gerarAssinatura() { return gerar(EVP_PKEY_ED25519); }
inline Par gerarTroca() { return gerar(EVP_PKEY_X25519); }

// A pública de uma secreta (para conferir a identidade lida do disco).
inline QByteArray publicaDe(int tipo, const QByteArray &secreta)
{
	QByteArray pub;
	if (secreta.size() != 32)
		return pub;
	EVP_PKEY *k = EVP_PKEY_new_raw_private_key(tipo, nullptr, u(secreta), 32);
	if (k) {
		size_t n = 32;
		pub.resize(32);
		if (EVP_PKEY_get_raw_public_key(k, reinterpret_cast<unsigned char *>(pub.data()), &n) != 1)
			pub.clear();
	}
	EVP_PKEY_free(k);
	return pub;
}

inline QByteArray assinar(const QByteArray &secreta, const QByteArray &msg)
{
	QByteArray sig;
	EVP_PKEY *k = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, u(secreta), 32);
	EVP_MD_CTX *c = EVP_MD_CTX_new();
	size_t n = ASSINATURA;
	sig.resize(ASSINATURA);
	if (!k || !c || EVP_DigestSignInit(c, nullptr, nullptr, nullptr, k) != 1 ||
	    EVP_DigestSign(c, reinterpret_cast<unsigned char *>(sig.data()), &n, u(msg), size_t(msg.size())) != 1 ||
	    n != ASSINATURA)
		qFatal("lume-recado: não assinou");
	EVP_MD_CTX_free(c);
	EVP_PKEY_free(k);
	return sig;
}

inline bool conferir(const QByteArray &publica, const QByteArray &msg, const QByteArray &sig)
{
	if (publica.size() != 32 || sig.size() != ASSINATURA)
		return false;
	EVP_PKEY *k = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, u(publica), 32);
	EVP_MD_CTX *c = EVP_MD_CTX_new();
	bool ok = k && c && EVP_DigestVerifyInit(c, nullptr, nullptr, nullptr, k) == 1 &&
		  EVP_DigestVerify(c, u(sig), ASSINATURA, u(msg), size_t(msg.size())) == 1;
	EVP_MD_CTX_free(c);
	EVP_PKEY_free(k);
	return ok;
}

// X25519; vazio se a outra ponta mandou um ponto ruim (o resultado zero).
inline QByteArray trocar(const QByteArray &secreta, const QByteArray &publica)
{
	QByteArray s;
	if (secreta.size() != 32 || publica.size() != 32)
		return s;
	EVP_PKEY *a = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr, u(secreta), 32);
	EVP_PKEY *b = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr, u(publica), 32);
	EVP_PKEY_CTX *c = a ? EVP_PKEY_CTX_new(a, nullptr) : nullptr;
	size_t n = 32;
	s.resize(32);
	if (!c || !b || EVP_PKEY_derive_init(c) != 1 || EVP_PKEY_derive_set_peer(c, b) != 1 ||
	    EVP_PKEY_derive(c, reinterpret_cast<unsigned char *>(s.data()), &n) != 1 || n != 32 ||
	    iguais(s, QByteArray(32, '\0')))
		s.clear();
	EVP_PKEY_CTX_free(c);
	EVP_PKEY_free(a);
	EVP_PKEY_free(b);
	return s;
}

inline QByteArray hkdf(const QByteArray &ikm, const QByteArray &sal, const QByteArray &info, int n)
{
	QByteArray saida(n, '\0');
	EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, nullptr);
	size_t t = size_t(n);
	if (!c || EVP_PKEY_derive_init(c) != 1 || EVP_PKEY_CTX_set_hkdf_md(c, EVP_sha256()) != 1 ||
	    EVP_PKEY_CTX_set1_hkdf_salt(c, u(sal), sal.size()) != 1 ||
	    EVP_PKEY_CTX_set1_hkdf_key(c, u(ikm), ikm.size()) != 1 ||
	    EVP_PKEY_CTX_add1_hkdf_info(c, u(info), info.size()) != 1 ||
	    EVP_PKEY_derive(c, reinterpret_cast<unsigned char *>(saida.data()), &t) != 1)
		qFatal("lume-recado: HKDF");
	EVP_PKEY_CTX_free(c);
	return saida;
}

// ChaCha20-Poly1305 (RFC 8439): o texto cifrado seguido da etiqueta.
inline QByteArray selar(const QByteArray &chave, const QByteArray &nonce, const QByteArray &aad,
			const QByteArray &claro)
{
	QByteArray saida(claro.size() + ETIQUETA, '\0');
	EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
	int n = 0, f = 0;
	unsigned char *o = reinterpret_cast<unsigned char *>(saida.data());
	if (!c || EVP_EncryptInit_ex(c, EVP_chacha20_poly1305(), nullptr, nullptr, nullptr) != 1 ||
	    EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_IVLEN, 12, nullptr) != 1 ||
	    EVP_EncryptInit_ex(c, nullptr, nullptr, u(chave), u(nonce)) != 1 ||
	    (!aad.isEmpty() && EVP_EncryptUpdate(c, nullptr, &n, u(aad), aad.size()) != 1) ||
	    EVP_EncryptUpdate(c, o, &n, u(claro), claro.size()) != 1 ||
	    EVP_EncryptFinal_ex(c, o + n, &f) != 1 ||
	    EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_GET_TAG, ETIQUETA, o + claro.size()) != 1)
		qFatal("lume-recado: não cifrou");
	EVP_CIPHER_CTX_free(c);
	return saida;
}

// Vazio (e ok = false) se a etiqueta não bate.
inline QByteArray abrir(const QByteArray &chave, const QByteArray &nonce, const QByteArray &aad,
			const QByteArray &selado, bool *ok)
{
	*ok = false;
	if (selado.size() < ETIQUETA)
		return {};
	const int m = selado.size() - ETIQUETA;
	QByteArray claro(m, '\0'), etiqueta = selado.right(ETIQUETA);
	EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
	int n = 0, f = 0;
	unsigned char *o = reinterpret_cast<unsigned char *>(claro.data());
	bool bom = c && EVP_DecryptInit_ex(c, EVP_chacha20_poly1305(), nullptr, nullptr, nullptr) == 1 &&
		   EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_IVLEN, 12, nullptr) == 1 &&
		   EVP_DecryptInit_ex(c, nullptr, nullptr, u(chave), u(nonce)) == 1 &&
		   (aad.isEmpty() || EVP_DecryptUpdate(c, nullptr, &n, u(aad), aad.size()) == 1) &&
		   EVP_DecryptUpdate(c, o, &n, u(selado), m) == 1 &&
		   EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_TAG, ETIQUETA, etiqueta.data()) == 1 &&
		   EVP_DecryptFinal_ex(c, o + n, &f) == 1;
	EVP_CIPHER_CTX_free(c);
	if (!bom)
		return {};
	*ok = true;
	return claro;
}

// --- o id, o PIN e o número de segurança -----------------------------------

inline QByteArray idDe(const QByteArray &ed)
{
	return sha256(QByteArray("lume-recado id") + ed);
}

inline QString pinDe(const QByteArray &id)
{
	return QString::fromLatin1(id.left(4).toHex().toUpper());
}

// O mesmo nas duas pontas: 30 algarismos, em 6 grupos de 5.
inline QString numeroSeguranca(const QByteArray &idA, const QByteArray &idB)
{
	const QByteArray h = sha256(QByteArray("lume-recado numero") + (idA < idB ? idA + idB : idB + idA));
	QString s;
	for (int g = 0; g < 6; g++) {
		quint64 v = 0;
		for (int i = 0; i < 5; i++)
			v = (v << 8) | quint8(h[g * 5 + i]);
		if (g)
			s += ' ';
		s += QString("%1").arg(v % 100000, 5, 10, QChar('0'));
	}
	return s;
}

// A marca que a máquina anuncia na rede local: só quem tem o cartão dela
// (os contatos) a reconhece, e ela muda todo dia.
inline QByteArray marcaDoDia(const QByteArray &id, qint64 dia)
{
	return sha256(QByteArray("lume-recado marca") + id + u64(quint64(dia))).left(16);
}

// --- a chave de entrega ----------------------------------------------------

struct Entrega {
	QByteArray publica; // X25519
	qint64 desde = 0;   // s
	QByteArray assinatura;
	QByteArray id() const { return sha256(QByteArray("lume-recado chave") + publica).left(8); }
	QByteArray bytes() const { return publica + u64(quint64(desde)) + assinatura; }
	static QByteArray paraAssinar(const QByteArray &pub, qint64 desde)
	{
		return QByteArray("lume-recado entrega 1") + pub + u64(quint64(desde));
	}
	static Entrega ler(const QByteArray &b, int p, const QByteArray &ed, bool *ok)
	{
		Entrega e;
		*ok = false;
		if (b.size() < p + ENTREGA)
			return e;
		e.publica = b.mid(p, 32);
		e.desde = qint64(le64(b, p + 32));
		e.assinatura = b.mid(p + 40, 64);
		*ok = conferir(ed, paraAssinar(e.publica, e.desde), e.assinatura);
		return e;
	}
};

// --- o cartão ----------------------------------------------------------------
//
// O que a pessoa passa para os outros (texto, "LUME-RECADO:..."):
//   1 | Ed (32) | chave de entrega (104) | nome (1 + n) | correio (1 + n)
//   | Ed do correio (32, se houver correio) | assinatura (64)

struct Cartao {
	QByteArray ed;
	Entrega entrega;
	QString nome, correio; // correio: "endereço:porta" (ou vazio)
	QByteArray correioEd;
	QByteArray id() const { return idDe(ed); }

	QByteArray semAssinatura() const
	{
		const QByteArray n = nome.toUtf8().left(64), c = correio.toUtf8().left(200);
		QByteArray b;
		b += char(VERSAO);
		b += ed;
		b += entrega.bytes();
		b += char(n.size());
		b += n;
		b += char(c.size());
		b += c;
		if (!c.isEmpty())
			b += correioEd;
		return b;
	}
	QByteArray bytes(const QByteArray &secreta) const
	{
		const QByteArray b = semAssinatura();
		return b + assinar(secreta, QByteArray("lume-recado cartao 1") + b);
	}
	static Cartao ler(const QByteArray &b, bool *ok)
	{
		Cartao c;
		*ok = false;
		if (b.size() < 1 + 32 + ENTREGA + 2 + ASSINATURA || b[0] != char(VERSAO))
			return c;
		c.ed = b.mid(1, 32);
		bool e = false;
		c.entrega = Entrega::ler(b, 33, c.ed, &e);
		int p = 33 + ENTREGA;
		const int nn = quint8(b[p++]);
		if (!e || p + nn + 1 > b.size())
			return c;
		c.nome = QString::fromUtf8(b.mid(p, nn));
		p += nn;
		const int nc = quint8(b[p++]);
		if (p + nc > b.size())
			return c;
		c.correio = QString::fromUtf8(b.mid(p, nc));
		p += nc;
		if (nc > 0) {
			if (p + 32 > b.size())
				return c;
			c.correioEd = b.mid(p, 32);
			p += 32;
		}
		if (b.size() != p + ASSINATURA)
			return c;
		*ok = conferir(c.ed, QByteArray("lume-recado cartao 1") + b.left(p), b.mid(p));
		return c;
	}
	static QString texto(const QByteArray &b)
	{
		return "LUME-RECADO:" + QString::fromLatin1(b.toBase64(QByteArray::Base64UrlEncoding |
								       QByteArray::OmitTrailingEquals));
	}
	static QByteArray deTexto(QString t)
	{
		t = t.trimmed();
		t.remove(QChar(' '));
		t.remove(QChar('\n'));
		if (!t.startsWith("LUME-RECADO:"))
			return {};
		return QByteArray::fromBase64(t.mid(12).toLatin1(), QByteArray::Base64UrlEncoding);
	}
};

// O cartão do correio (para pôr no seu): "LUME-CORREIO:" Ed (32).
inline QString cartaoCorreio(const QByteArray &ed)
{
	return "LUME-CORREIO:" + QString::fromLatin1(ed.toBase64(QByteArray::Base64UrlEncoding |
								  QByteArray::OmitTrailingEquals));
}

inline QByteArray deCartaoCorreio(QString t)
{
	t = t.trimmed();
	if (!t.startsWith("LUME-CORREIO:"))
		return {};
	QByteArray ed = QByteArray::fromBase64(t.mid(13).toLatin1(), QByteArray::Base64UrlEncoding);
	return ed.size() == 32 ? ed : QByteArray();
}

// --- o envelope --------------------------------------------------------------

struct Mensagem {
	QByteArray remetente; // Ed
	Tipo tipo = TEXTO;
	QByteArray id;        // 16
	qint64 quando = 0;    // ms
	Entrega entregaRemetente;
	QByteArray dados;
};

inline QByteArray idEnvelope(const QByteArray &env)
{
	return sha256(env).left(16);
}

inline QByteArray destinoDe(const QByteArray &env)
{
	return env.size() >= CABECALHO ? env.mid(3, 32) : QByteArray();
}

inline qint64 expiraDe(const QByteArray &env)
{
	return env.size() >= CABECALHO ? qint64(le64(env, 43)) : 0;
}

inline bool pareceEnvelope(const QByteArray &env)
{
	return env.size() >= CABECALHO + 32 + 64 + 1 + 16 + 8 + ENTREGA + ETIQUETA && env.size() <= MAX_ENVELOPE &&
	       env.startsWith(QByteArray("LR") + char(VERSAO));
}

// Sela uma mensagem para a chave de entrega do destino.
inline QByteArray selarEnvelope(const QByteArray &minhaSecreta, const QByteArray &meuEd,
				const Entrega &minhaEntrega, const QByteArray &destinoEd,
				const Entrega &entregaDestino, Tipo tipo, const QByteArray &idMsg,
				const QByteArray &dados, qint64 agoraMs)
{
	const Par ef = gerarTroca();
	const QByteArray destino = idDe(destinoEd), chaveId = entregaDestino.id();
	QByteArray cab = QByteArray("LR") + char(VERSAO);
	cab += destino;
	cab += chaveId;
	cab += u64(quint64(agoraMs / 1000 + VALIDADE));
	cab += ef.publica;
	QByteArray corpo;
	corpo += char(tipo);
	corpo += idMsg;
	corpo += u64(quint64(agoraMs));
	corpo += minhaEntrega.bytes();
	corpo += dados;
	const QByteArray sig = assinar(minhaSecreta, QByteArray("lume-recado msg 1") + cab + corpo);
	const QByteArray dh = trocar(ef.secreta, entregaDestino.publica);
	if (dh.isEmpty())
		return {};
	const QByteArray k = hkdf(dh, destino + chaveId,
				  QByteArray("lume-recado envelope 1") + ef.publica + entregaDestino.publica, 44);
	return cab + selar(k.left(32), k.mid(32, 12), cab, meuEd + sig + corpo);
}

// Abre um envelope com uma das minhas chaves de entrega (a secreta e a
// pública da que o envelope diz). ok = false se não é para mim, foi
// mexido, ou a assinatura não confere.
inline Mensagem abrirEnvelope(const QByteArray &env, const QByteArray &secretaEntrega,
			      const QByteArray &publicaEntrega, bool *ok)
{
	Mensagem m;
	*ok = false;
	if (!pareceEnvelope(env))
		return m;
	const QByteArray cab = env.left(CABECALHO), destino = env.mid(3, 32), chaveId = env.mid(35, 8),
			 ef = env.mid(51, 32);
	const QByteArray dh = trocar(secretaEntrega, ef);
	if (dh.isEmpty())
		return m;
	const QByteArray k = hkdf(dh, destino + chaveId, QByteArray("lume-recado envelope 1") + ef + publicaEntrega, 44);
	bool aberto = false;
	const QByteArray c = abrir(k.left(32), k.mid(32, 12), cab, env.mid(CABECALHO), &aberto);
	if (!aberto || c.size() < 32 + 64 + 1 + 16 + 8 + ENTREGA)
		return m;
	m.remetente = c.left(32);
	const QByteArray sig = c.mid(32, 64), corpo = c.mid(96);
	if (!conferir(m.remetente, QByteArray("lume-recado msg 1") + cab + corpo, sig))
		return m;
	m.tipo = Tipo(quint8(corpo[0]));
	m.id = corpo.mid(1, 16);
	m.quando = qint64(le64(corpo, 17));
	bool e = false;
	m.entregaRemetente = Entrega::ler(corpo, 25, m.remetente, &e);
	if (!e)
		return m;
	m.dados = corpo.mid(25 + ENTREGA);
	*ok = true;
	return m;
}

// --- os pedaços de arquivo e os grupos ---------------------------------------
//
//   pedaço = grupo (16; zeros numa conversa a dois) | arquivo (16) | índice (4)
//            | total (4) | tamanho (8) | SHA-256 do arquivo (32)
//            | nome (1 + n) | os bytes
//   grupo  = grupo (16) | versão (8) | Ed do administrador (32) | nome (1 + n)
//            | membros (1) | por membro: Ed (32) | chave de entrega (104, que o
//            membro assinou) | nome (1 + n) | correio (1 + n) [| Ed do correio]

inline QByteArray u32(quint32 v)
{
	QByteArray b(4, '\0');
	for (int i = 3; i >= 0; i--, v >>= 8)
		b[i] = char(v & 0xff);
	return b;
}

inline quint32 le32(const QByteArray &b, int p)
{
	quint32 v = 0;
	for (int i = 0; i < 4; i++)
		v = (v << 8) | quint8(b[p + i]);
	return v;
}

struct Pedaco {
	QByteArray grupo, arquivo, sha;
	quint32 indice = 0, total = 0;
	qint64 tamanho = 0;
	QString nome;
	QByteArray bytes;

	QByteArray serializar() const
	{
		const QByteArray n = nome.toUtf8().left(200);
		return grupo + arquivo + u32(indice) + u32(total) + u64(quint64(tamanho)) + sha + char(n.size()) + n + bytes;
	}
	static Pedaco ler(const QByteArray &d, bool *ok)
	{
		Pedaco p;
		*ok = false;
		if (d.size() < 16 + 16 + 4 + 4 + 8 + 32 + 1)
			return p;
		p.grupo = d.left(16);
		p.arquivo = d.mid(16, 16);
		p.indice = le32(d, 32);
		p.total = le32(d, 36);
		p.tamanho = qint64(le64(d, 40));
		p.sha = d.mid(48, 32);
		const int nn = quint8(d[80]);
		if (d.size() < 81 + nn)
			return p;
		p.nome = QString::fromUtf8(d.mid(81, nn));
		p.bytes = d.mid(81 + nn);
		*ok = p.total > 0 && p.indice < p.total && p.tamanho >= 0 && p.tamanho <= MAX_ARQUIVO &&
		      p.bytes.size() <= PEDACO && qint64(p.total) == (p.tamanho + PEDACO - 1) / PEDACO + (p.tamanho == 0);
		return p;
	}
};

struct Membro {
	QByteArray ed;
	Entrega entrega;
	QString nome, correio;
	QByteArray correioEd;
};

struct InfoGrupo {
	QByteArray id, admin;
	quint64 versao = 0;
	QString nome;
	QList<Membro> membros;

	QByteArray serializar() const
	{
		const QByteArray n = nome.toUtf8().left(64);
		QByteArray b = id + u64(versao) + admin + char(n.size()) + n + char(membros.size());
		for (const Membro &m : membros) {
			const QByteArray mn = m.nome.toUtf8().left(64), mc = m.correio.toUtf8().left(200);
			b += m.ed + m.entrega.bytes() + char(mn.size()) + mn + char(mc.size()) + mc;
			if (!mc.isEmpty())
				b += m.correioEd;
		}
		return b;
	}
	// ok = false se algum membro não confere (a chave de entrega é assinada
	// por ele mesmo, então o administrador não a inventa).
	static InfoGrupo ler(const QByteArray &d, bool *ok)
	{
		InfoGrupo g;
		*ok = false;
		if (d.size() < 16 + 8 + 32 + 2)
			return g;
		g.id = d.left(16);
		g.versao = le64(d, 16);
		g.admin = d.mid(24, 32);
		int p = 56;
		const int nn = quint8(d[p++]);
		if (p + nn + 1 > d.size())
			return g;
		g.nome = QString::fromUtf8(d.mid(p, nn));
		p += nn;
		const int n = quint8(d[p++]);
		if (n > MAX_MEMBROS)
			return g;
		for (int i = 0; i < n; i++) {
			Membro m;
			if (p + 32 + ENTREGA + 2 > d.size())
				return g;
			m.ed = d.mid(p, 32);
			bool e = false;
			m.entrega = Entrega::ler(d, p + 32, m.ed, &e);
			if (!e)
				return g;
			p += 32 + ENTREGA;
			const int mn = quint8(d[p++]);
			if (p + mn + 1 > d.size())
				return g;
			m.nome = QString::fromUtf8(d.mid(p, mn));
			p += mn;
			const int mc = quint8(d[p++]);
			if (p + mc > d.size())
				return g;
			m.correio = QString::fromUtf8(d.mid(p, mc));
			p += mc;
			if (mc > 0) {
				if (p + 32 > d.size())
					return g;
				m.correioEd = d.mid(p, 32);
				p += 32;
			}
			g.membros.append(m);
		}
		*ok = p == d.size();
		return g;
	}
};

// --- o canal -----------------------------------------------------------------
//
// Uma máquina de estados sem rede: quem usa dá os bytes que chegaram e
// manda os que ela devolve. Quem conecta sabe (ou não) a Ed esperada da
// outra ponta; quem atende fica sabendo quem é.

class Canal
{
public:
	enum Papel { CLIENTE, SERVIDOR };
	enum Estado { ESPERANDO, PRONTO, FALHOU };

	Canal(Papel p, const QByteArray &minhaSecreta, const QByteArray &meuEd)
		: papel_(p), secreta_(minhaSecreta), ed_(meuEd), ef_(gerarTroca()) {}

	// O que o cliente manda primeiro.
	QByteArray comecar() { return QByteArray("LRC1") + ef_.publica; }

	Estado estado() const { return estado_; }
	QByteArray outroEd() const { return outroEd_; }
	QString erro() const { return erro_; }

	// Dá os bytes que chegaram; devolve o que mandar. As mensagens que
	// chegaram prontas vão para "recebidas".
	QByteArray receber(const QByteArray &bytes, QList<QByteArray> *recebidas)
	{
		buf_ += bytes;
		QByteArray saida;
		for (;;) {
			if (estado_ == FALHOU)
				return saida;
			if (estado_ == PRONTO) {
				if (buf_.size() < 4)
					return saida;
				const quint32 n = (quint32(quint8(buf_[0])) << 24) | (quint32(quint8(buf_[1])) << 16) |
						  (quint32(quint8(buf_[2])) << 8) | quint8(buf_[3]);
				if (n > MAX_QUADRO + ETIQUETA)
					return falhar("quadro grande demais"), saida;
				if (buf_.size() < 4 + int(n))
					return saida;
				bool ok = false;
				const QByteArray claro = abrir(chaveRecebe_, nonce(contaRecebe_++), {}, buf_.mid(4, n), &ok);
				buf_.remove(0, 4 + int(n));
				if (!ok)
					return falhar("quadro mexido"), saida;
				recebidas->append(claro);
				continue;
			}
			// O aperto de mão.
			if (papel_ == SERVIDOR && passo_ == 0) {
				if (buf_.size() < 36)
					return saida;
				if (!buf_.startsWith("LRC1"))
					return falhar("não é o lume-recado"), saida;
				efOutro_ = buf_.mid(4, 32);
				buf_.remove(0, 36);
				if (!derivar(efOutro_, ef_.publica))
					return saida;
				const QByteArray sig = assinar(secreta_, QByteArray("lume-recado canal S") + efOutro_ + ef_.publica);
				saida += ef_.publica + selar(hsS_, nonce(0), {}, ed_ + sig);
				passo_ = 1;
				continue;
			}
			if (papel_ == CLIENTE && passo_ == 0) {
				if (buf_.size() < 32 + 96 + ETIQUETA)
					return saida;
				efOutro_ = buf_.left(32);
				const QByteArray sel = buf_.mid(32, 96 + ETIQUETA);
				buf_.remove(0, 32 + 96 + ETIQUETA);
				if (!derivar(ef_.publica, efOutro_))
					return saida;
				bool ok = false;
				const QByteArray c = abrir(hsS_, nonce(0), {}, sel, &ok);
				if (!ok || !conferir(c.left(32), QByteArray("lume-recado canal S") + ef_.publica + efOutro_, c.mid(32)))
					return falhar("a outra ponta não provou quem é"), saida;
				outroEd_ = c.left(32);
				const QByteArray sig = assinar(secreta_, QByteArray("lume-recado canal C") + ef_.publica + efOutro_ + outroEd_);
				saida += selar(hsC_, nonce(0), {}, ed_ + sig);
				estado_ = PRONTO;
				continue;
			}
			if (papel_ == SERVIDOR && passo_ == 1) {
				if (buf_.size() < 96 + ETIQUETA)
					return saida;
				bool ok = false;
				const QByteArray c = abrir(hsC_, nonce(0), {}, buf_.left(96 + ETIQUETA), &ok);
				buf_.remove(0, 96 + ETIQUETA);
				if (!ok || !conferir(c.left(32), QByteArray("lume-recado canal C") + efOutro_ + ef_.publica + ed_, c.mid(32)))
					return falhar("a outra ponta não provou quem é"), saida;
				outroEd_ = c.left(32);
				estado_ = PRONTO;
				continue;
			}
			return saida;
		}
	}

	QByteArray quadro(const QByteArray &claro)
	{
		const QByteArray s = selar(chaveManda_, nonce(contaManda_++), {}, claro);
		const quint32 n = quint32(s.size());
		QByteArray b(4, '\0');
		b[0] = char(n >> 24);
		b[1] = char(n >> 16);
		b[2] = char(n >> 8);
		b[3] = char(n);
		return b + s;
	}

private:
	static QByteArray nonce(quint64 n) { return QByteArray(4, '\0') + u64(n); }

	void falhar(const QString &e)
	{
		estado_ = FALHOU;
		erro_ = e;
	}

	bool derivar(const QByteArray &efC, const QByteArray &efS)
	{
		const QByteArray dh = trocar(ef_.secreta, papel_ == CLIENTE ? efS : efC);
		if (dh.isEmpty()) {
			falhar("chave efêmera ruim");
			return false;
		}
		const QByteArray k = hkdf(dh, efC + efS, "lume-recado canal 1", 128);
		hsS_ = k.left(32);
		hsC_ = k.mid(32, 32);
		const QByteArray s2c = k.mid(64, 32), c2s = k.mid(96, 32);
		chaveManda_ = papel_ == CLIENTE ? c2s : s2c;
		chaveRecebe_ = papel_ == CLIENTE ? s2c : c2s;
		return true;
	}

	Papel papel_;
	QByteArray secreta_, ed_;
	Par ef_;
	QByteArray efOutro_, outroEd_, hsS_, hsC_, chaveManda_, chaveRecebe_, buf_;
	quint64 contaManda_ = 0, contaRecebe_ = 0;
	int passo_ = 0;
	Estado estado_ = ESPERANDO;
	QString erro_;
};

// As mensagens dentro do canal: tipo (1) | dados.
enum Quadro : uint8_t {
	Q_TENHO = 1,    // (id do envelope 16 | destino 32)...: o que posso dar
	Q_QUERO = 2,    // ids: o que quero
	Q_ENVELOPE = 3, // um envelope
	Q_RECEBI = 4,   // ids: guardei (o correio e o destino respondem)
	Q_FIM = 5,      // não tenho mais nada
	Q_CARTAO = 6,   // o meu cartão (para quem está adicionando)
	Q_VOZ = 7,      // uma chamada de voz: o pedido (1) | a chamada (16) | ... (veja lume-recado/voz.h)
};

} // namespace recado
