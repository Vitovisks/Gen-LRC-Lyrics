// lrc_session.cpp
#include "lrc_session.h"

void LrcSession::Open(const LrcDocument& d)
{
    doc = d;
    saved = d.GetEditorText();
    disk = d.Serialize();
    forced = false;
}

void LrcSession::Restore(const LrcDocument& recovered, const std::string& onDisk)
{
    Open(recovered);
    disk = onDisk;
    forced = true;
}

LrcResult LrcSession::Build(const std::u16string& text, bool toUtf8, LrcDocument& out) const
{
    out = doc;
    if (toUtf8 && (out.Encoding() == LRC_ANSI || out.Encoding() == LRC_ANSI_BOM))
    {
        LrcResult r = out.ConvertTo(out.Encoding() == LRC_ANSI_BOM ? LRC_UTF8_BOM : LRC_UTF8);
        if (r != LRC_OK) return r;
    }
    if (text == saved) return LRC_OK;
    return out.SetEditorText(text);
}

void LrcSession::Commit(const LrcDocument& written)
{
    Open(written);
}
