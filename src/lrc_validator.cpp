// lrc_validator.cpp - verificacoes tradicionais de LRC.
// Enhanced LRC (<mm:ss.xx>) e tags desconhecidas NAO sao tratados como problema.
#include <stdio.h>
#include <string.h>
#include <algorithm>
#include <map>
#include "lrc_validator.h"

namespace {

typedef std::u16string U;
const size_t kMaxIssues = 1000;          // limite de ocorrencias guardadas (erros e avisos)
const size_t kMaxMetaInfos = 30;

bool IsDig(char16_t c) { return c >= u'0' && c <= u'9'; }
bool IsWs(char16_t c)  { return c == u' ' || c == u'\t' || c == 0xFEFF || c == 0x3000 || c == 0x00A0; }

U Trim(const U& s)
{
    size_t a = 0, b = s.size();
    while (a < b && IsWs(s[a])) a++;
    while (b > a && IsWs(s[b - 1])) b--;
    return s.substr(a, b - a);
}

U Ascii(const char* s) { U r; while (*s) r.push_back((unsigned char)*s++); return r; }
U Num(long v) { char b[32]; snprintf(b, 32, "%ld", v); return Ascii(b); }

U Fmt(long ms)
{
    char b[48];
    snprintf(b, 48, "%02ld:%02ld.%02ld", ms / 60000, (ms / 1000) % 60, (ms % 1000) / 10);
    return Ascii(b);
}

U Shown(const U& s) { return s.size() <= 48 ? s : s.substr(0, 48) + u"..."; }

U EncodingName(LrcEncoding e)
{
    switch (e)
    {
    case LRC_UTF8:     return u"UTF-8";
    case LRC_UTF8_BOM: return u"UTF-8 com BOM";
    case LRC_UTF16_LE: return u"UTF-16 LE";
    case LRC_UTF16_BE: return u"UTF-16 BE";
    case LRC_ANSI:     return u"ANSI";
    default:           return u"ANSI com BOM";
    }
}

enum Kind { K_TIME, K_BADSEC, K_MALFORMED, K_META, K_OTHER };

// classifica o conteudo entre [ e ]
Kind Classify(const U& t, long& ms, U& key, U& val)
{
    if (t.empty()) return K_OTHER;
    if (IsDig(t[0]))                                    // parece um timestamp
    {
        size_t i = 0, n1 = 0, n2 = 0, n3 = 0;
        long mm = 0, ss = 0, fr = 0;
        while (i < t.size() && IsDig(t[i])) { mm = mm * 10 + (t[i] - u'0'); i++; if (++n1 > 3) return K_MALFORMED; }
        if (i >= t.size() || t[i] != u':') return K_MALFORMED;
        i++;
        while (i < t.size() && IsDig(t[i])) { ss = ss * 10 + (t[i] - u'0'); i++; if (++n2 > 2) return K_MALFORMED; }
        if (n2 == 0) return K_MALFORMED;
        if (i < t.size())
        {
            if (t[i] != u'.' && t[i] != u':') return K_MALFORMED;
            i++;
            while (i < t.size() && IsDig(t[i])) { fr = fr * 10 + (t[i] - u'0'); i++; if (++n3 > 3) return K_MALFORMED; }
            if (n3 == 0 || i != t.size()) return K_MALFORMED;
            for (size_t k = n3; k < 3; k++) fr *= 10;
        }
        if (ss > 59) return K_BADSEC;
        ms = mm * 60000 + ss * 1000 + fr;
        return K_TIME;
    }
    size_t colon = t.find(u':');
    if (colon != U::npos && colon > 0 && colon <= 16)    // [chave:valor]
    {
        bool ok = (t[0] >= u'A' && t[0] <= u'Z') || (t[0] >= u'a' && t[0] <= u'z');
        for (size_t i = 0; ok && i < colon; i++)
        {
            char16_t c = t[i];
            ok = IsDig(c) || (c >= u'A' && c <= u'Z') || (c >= u'a' && c <= u'z') || c == u'_' || c == u'-';
        }
        if (ok)
        {
            key = t.substr(0, colon);
            for (size_t i = 0; i < key.size(); i++) if (key[i] >= u'A' && key[i] <= u'Z') key[i] = (char16_t)(key[i] + 32);
            val = Trim(t.substr(colon + 1));
            return K_META;
        }
    }
    return K_OTHER;                                      // [Verso 1], [Refrao]... : permitido
}

bool IsStandardKey(const U& k)
{
    static const char16_t* const keys[] = { u"ar", u"ti", u"al", u"au", u"by", u"length", u"offset", u"re", u"ve", u"la" };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) if (k == keys[i]) return true;
    return false;
}

// tira as marcas <mm:ss.xx> do Enhanced LRC so para saber se ha texto
U StripEnhanced(U b)
{
    size_t a = 0;
    while ((a = b.find(u'<', a)) != U::npos)
    {
        size_t e = b.find(u'>', a);
        if (e == U::npos) break;
        bool ok = e > a + 1;
        for (size_t j = a + 1; ok && j < e; j++) ok = IsDig(b[j]) || b[j] == u':' || b[j] == u'.';
        if (ok) b.erase(a, e - a + 1); else a = e + 1;
    }
    return Trim(b);
}

bool ParseOffset(const U& v, long& out)
{
    size_t i = 0;
    bool neg = false;
    if (i < v.size() && (v[i] == u'+' || v[i] == u'-')) { neg = v[i] == u'-'; i++; }
    if (i >= v.size()) return false;
    long r = 0;
    for (; i < v.size(); i++)
    {
        if (!IsDig(v[i]) || r > 100000000) return false;
        r = r * 10 + (v[i] - u'0');
    }
    out = neg ? -r : r;
    return true;
}

} // namespace

void ValidateLrc(const LrcDocument& doc, LrcReport& rep)
{
    rep = LrcReport();
    const size_t n = doc.LineCount();
    rep.lineCount = (int)n;
    rep.encoding = EncodingName(doc.Encoding());

    size_t stored = 0;
    auto add = [&](LrcSeverity sev, int line, const U& msg, const U& sug)
    {
        if (sev == LRC_SEV_ERROR) rep.errors++;
        else if (sev == LRC_SEV_WARNING) rep.warnings++;
        else rep.infos++;
        if (sev != LRC_SEV_INFO)
        {
            if (stored >= kMaxIssues) { rep.truncated = true; return; }
            stored++;
        }
        LrcIssue is = { sev, line, msg, sug };
        rep.issues.push_back(is);
    };

    std::vector<U> lines(n);
    bool anyContent = false;
    for (size_t i = 0; i < n; i++)
    {
        lines[i] = doc.LineText(i);
        if (!anyContent && !Trim(lines[i]).empty()) anyContent = true;
    }

    std::map<U, int> metaFirst;
    std::map<U, U>   metaValue;
    std::vector<std::pair<U, U> > metaList;
    std::map<long, int> timeFirst;
    std::vector<std::pair<int, U> > untimed;
    long prevFirst = 0;
    int  prevLine = 0, markers = 0;
    long lastOffset = 0;
    bool offsetSeen = false;

    if (!anyContent)
    {
        add(LRC_SEV_ERROR, 0, u"Arquivo vazio: não há nenhum conteúdo.",
            u"Escreva a letra ou abra outro arquivo.");
    }
    else for (size_t i = 0; i < n; i++)
    {
        const int ln = (int)i + 1;
        if (lines[i].empty()) continue;                         // linha em branco: normal
        U line = Trim(lines[i]);
        if (line.empty())
        {
            add(LRC_SEV_WARNING, ln, u"Linha só com espaços ou caracteres invisíveis.",
                u"Apague os espaços ou a linha inteira.");
            continue;
        }
        if (line[0] == u'#') continue;                          // comentario

        std::vector<long> times;
        bool hadMeta = false, hadOther = false, hadBad = false, unclosed = false;
        size_t k = 0;
        while (k < line.size() && line[k] == u'[')
        {
            size_t c = line.find(u']', k);
            if (c == U::npos)
            {
                bool timeLike = k + 1 < line.size() && IsDig(line[k + 1]);
                add(timeLike ? LRC_SEV_ERROR : LRC_SEV_WARNING, ln,
                    U(u"Tag não fechada: falta o ] em \"") + Shown(line.substr(k)) + u"\"",
                    u"Feche a tag com ].");
                unclosed = hadBad = true;
                break;
            }
            U tag = line.substr(k + 1, c - k - 1), key, val;
            long ms = 0;
            switch (Classify(tag, ms, key, val))
            {
            case K_TIME:
                times.push_back(ms);
                break;
            case K_BADSEC:
                add(LRC_SEV_ERROR, ln, U(u"Segundos fora do intervalo (00 a 59): [") + Shown(tag) + u"]",
                    u"Use segundos de 00 a 59. Um minuto e quinze segundos é [01:15.00].");
                hadBad = true;
                break;
            case K_MALFORMED:
                add(LRC_SEV_ERROR, ln, U(u"Timestamp malformado: [") + Shown(tag) + u"]",
                    u"O formato esperado é [mm:ss.xx], por exemplo [01:23.45].");
                hadBad = true;
                break;
            case K_META:
                hadMeta = true;
                if (IsStandardKey(key))
                {
                    auto it = metaFirst.find(key);
                    if (it != metaFirst.end())
                        add(LRC_SEV_WARNING, ln, U(u"Metadado [") + key + u":] repetido (primeira vez na linha " +
                            Num(it->second) + u").", u"Mantenha apenas uma ocorrência.");
                    else { metaFirst[key] = ln; metaValue[key] = val; }
                }
                if (key == u"offset")
                {
                    long v = 0;
                    if (ParseOffset(val, v)) { offsetSeen = true; lastOffset = v; }
                    else add(LRC_SEV_WARNING, ln, U(u"Valor de offset inválido: \"") + Shown(val) + u"\"",
                             u"Use um número inteiro em milissegundos, como [offset:+250].");
                }
                {
                    bool seen = false;
                    for (size_t m = 0; m < metaList.size(); m++) if (metaList[m].first == key) seen = true;
                    if (!seen) metaList.push_back(std::make_pair(key, val));
                }
                break;
            default:
                hadOther = true;
                markers++;
                break;
            }
            k = c + 1;
        }
        if (unclosed) continue;

        U body = k < line.size() ? line.substr(k) : U();
        if (!times.empty())
        {
            for (size_t t = 0; t < times.size(); t++)
            {
                rep.timestampCount++;
                auto it = timeFirst.find(times[t]);
                if (it == timeFirst.end()) timeFirst[times[t]] = ln;
                else add(LRC_SEV_WARNING, ln, U(u"Timestamp duplicado [") + Fmt(times[t]) +
                         u"] (já usado na linha " + Num(it->second) + u").",
                         u"Ajuste um dos tempos. Se as linhas devem aparecer juntas, pode manter.");
            }
            if (prevLine && times[0] < prevFirst)
                add(LRC_SEV_WARNING, ln, U(u"Timestamp fora de ordem: [") + Fmt(times[0]) + u"] vem depois de [" +
                    Fmt(prevFirst) + u"] (linha " + Num(prevLine) + u").",
                    u"Mova a linha para o lugar certo. O plugin reordena na reprodução, mas o arquivo fica mais claro em ordem.");
            prevFirst = times[0];
            prevLine = ln;

            if (StripEnhanced(body).empty())
                add(LRC_SEV_WARNING, ln, u"Linha com timestamp, mas sem texto.",
                    u"Se for uma pausa instrumental, pode ignorar este aviso.");
            else
            {
                rep.lyricLineCount++;
                size_t p = 0;
                while ((p = body.find(u'[', p)) != U::npos)     // tempo no meio do texto
                {
                    size_t e = body.find(u']', p);
                    if (e == U::npos) break;
                    U key, val;
                    long ms = 0;
                    if (Classify(body.substr(p + 1, e - p - 1), ms, key, val) == K_TIME)
                    {
                        add(LRC_SEV_WARNING, ln, U(u"Tag de tempo no meio do texto: ") + body.substr(p, e - p + 1) +
                            u" (será exibida como texto).", u"Coloque o timestamp no começo da linha ou apague-o.");
                        break;
                    }
                    p = e + 1;
                }
            }
        }
        else if (!hadBad && !hadMeta && !hadOther)             // texto simples, sem tempo
        {
            U text = StripEnhanced(body);
            if (!text.empty()) { rep.lyricLineCount++; untimed.push_back(std::make_pair(ln, text)); }
        }
    }

    if (anyContent)
    {
        if (rep.timestampCount == 0)
            add(LRC_SEV_WARNING, 0, u"Arquivo sem nenhum timestamp válido.",
                u"Sem tempos, a letra é exibida como texto fixo, sem sincronizar com a música.");
        else
            for (size_t i = 0; i < untimed.size(); i++)
                add(LRC_SEV_WARNING, untimed[i].first, U(u"Linha de letra sem timestamp: \"") + Shown(untimed[i].second) + u"\"",
                    u"Acrescente [mm:ss.xx] no começo. Em letras sincronizadas esta linha não é exibida.");

        static const struct { const char16_t* key; const char16_t* what; const char16_t* example; } need[] = {
            { u"ar", u"artista", u"Artista" }, { u"ti", u"título", u"Título da música" } };
        for (int m = 0; m < 2; m++)
        {
            U key = need[m].key;
            auto it = metaFirst.find(key);
            if (it == metaFirst.end())
                add(LRC_SEV_WARNING, 0, U(u"Sem o metadado [") + key + u":] (" + need[m].what + u").",
                    U(u"Acrescente [") + key + u":" + need[m].example + u"] no início do arquivo.");
            else if (metaValue[key].empty())
                add(LRC_SEV_WARNING, it->second, U(u"O metadado [") + key + u":] está vazio.",
                    U(u"Preencha o valor, como [") + key + u":" + need[m].example + u"].");
        }
    }

    // informacoes
    add(LRC_SEV_INFO, 0, U(u"Linhas no arquivo: ") + Num(rep.lineCount), U());
    add(LRC_SEV_INFO, 0, U(u"Timestamps válidos encontrados: ") + Num(rep.timestampCount), U());
    add(LRC_SEV_INFO, 0, U(u"Linhas de letra: ") + Num(rep.lyricLineCount), U());
    add(LRC_SEV_INFO, 0, U(u"Codificação detectada: ") + rep.encoding, U());
    rep.hasOffset = offsetSeen;
    rep.offsetMs = (int)lastOffset;
    add(LRC_SEV_INFO, 0, offsetSeen ? U(u"Offset: ") + (lastOffset >= 0 ? U(u"+") : U()) + Num(lastOffset) + u" ms"
                                    : U(u"Offset: não definido"), U());
    if (metaList.empty()) add(LRC_SEV_INFO, 0, u"Metadados: nenhum identificado", U());
    for (size_t m = 0; m < metaList.size(); m++)
    {
        rep.metadata.push_back(metaList[m].first + u"=" + metaList[m].second);
        if (m < kMaxMetaInfos)
            add(LRC_SEV_INFO, 0, U(u"Metadado [") + metaList[m].first + u":] = " + Shown(metaList[m].second) +
                (IsStandardKey(metaList[m].first) ? U() : U(u"  (tag não padrão, preservada)")), U());
    }
    if (markers > 0)
        add(LRC_SEV_INFO, 0, Num(markers) + u" marcador(es) ou tag(s) sem valor, como [Verso 1]: preservados, não são erros.", U());

    // problemas primeiro, por linha; as informacoes no fim
    std::stable_sort(rep.issues.begin(), rep.issues.end(), [](const LrcIssue& a, const LrcIssue& b) {
        bool ia = a.severity == LRC_SEV_INFO, ib = b.severity == LRC_SEV_INFO;
        if (ia != ib) return !ia;
        if (a.line != b.line) return a.line < b.line;
        return a.severity > b.severity; });

    if (rep.truncated)
    {
        LrcIssue is = { LRC_SEV_WARNING, 0,
                        U(u"Há mais ocorrências do que as ") + Num((long)kMaxIssues) + u" listadas. Corrija as primeiras e valide de novo.", U() };
        rep.issues.insert(rep.issues.begin(), is);
    }
}
