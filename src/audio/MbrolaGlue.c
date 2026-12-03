/* MBROLA behind a plain C face (see MbrolaGlue.h). The phonemes come from our own Parser (a list
 * given per call), not from .pho text. */
#include "audio/MbrolaGlue.h"
#include "multichannel.h"
#include "hash_tab.h"
#include "zstring_list.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* (multichannel.h names it reset_error_MBR2; the library defines this one) */
void resetError_MBR2(void);

typedef struct {
    const char* const* names;
    const float* lengths;
    float f0;
    int n, i, tail; /* tail: two closing silences, then a flush (else the last diphone is lost) */
} Feed;

struct MbVoice {
    Database* db;
    Mbrola* mb;
    Parser parser;
    Feed feed;
};

static StatePhone feed_next(Parser* ps, Phone** ph)
{
    Feed* f = (Feed*)ps->self;
    const char* name;
    float len;
    if (f->i < f->n) { name = f->names[f->i]; len = f->lengths[f->i]; f->i++; }
    else if (f->tail < 2) { name = "_"; len = 50; f->tail++; }
    else return PHO_FLUSH;
    Phone* p = init_Phone((char*)name, len);
    appendf0_Phone(p, 0, f->f0);
    appendf0_Phone(p, 100, f->f0);
    *ph = p;
    return PHO_OK;
}
static void feed_reset(Parser* ps) { Feed* f = (Feed*)ps->self; f->i = 0; f->tail = 0; }
static void feed_close(Parser* ps) { (void)ps; }

MbVoice* mbv_open(const char* path, char* err, int errlen)
{
    MbVoice* v = (MbVoice*)calloc(1, sizeof(MbVoice));
    if (!v) return NULL;
    v->db = init_DatabaseMBR2((char*)path, NULL, NULL);
    if (!v->db) {
        if (err && errlen > 0) {
            char e[256] = "";
            lastErrorStr_MBR2(e, sizeof e);
            snprintf(err, (size_t)errlen, "not an MBROLA voice: %s %s", path, e);
        }
        resetError_MBR2();
        free(v);
        return NULL;
    }
    v->parser.self = &v->feed;
    v->parser.reset_Parser = feed_reset;
    v->parser.close_Parser = feed_close;
    v->parser.nextphone_Parser = feed_next;
    v->mb = init_MBR2(v->db, &v->parser);
    if (!v->mb) {
        if (err && errlen > 0) snprintf(err, (size_t)errlen, "MBROLA could not start with %s", path);
        close_DatabaseMBR2(v->db);
        free(v);
        return NULL;
    }
    setNoError_MBR2(v->mb, 1); /* a missing diphone: silence, not an error */
    return v;
}

void mbv_close(MbVoice* v)
{
    if (!v) return;
    close_MBR2(v->mb);
    close_DatabaseMBR2(v->db);
    free(v);
}

int mbv_rate(const MbVoice* v) { return v ? v->db->Freq : 16000; }

int mbv_has(const MbVoice* v, const char* phoneme)
{
    if (!v || !phoneme) return 0;
    ZStringList* z = v->db->diphone_table->auxiliary_tab;
    for (int i = 0; i < size_ZStringList(z); i++)
        if (strcmp(decode_ZStringList(z, (PhonemeCode)i), phoneme) == 0) return 1;
    return 0;
}

int mbv_phonemes(const MbVoice* v, char* out, int len)
{
    if (!v || !out || len <= 0) return 0;
    out[0] = 0;
    ZStringList* z = v->db->diphone_table->auxiliary_tab;
    int used = 0;
    for (int i = 0; i < size_ZStringList(z); i++) {
        const char* p = decode_ZStringList(z, (PhonemeCode)i);
        const int w = snprintf(out + used, (size_t)(len - used), "%s%s", used ? " " : "", p);
        if (w < 0 || used + w >= len) break;
        used += w;
    }
    return used;
}

int mbv_synth(MbVoice* v, const char* const* names, const float* lengths, int n, float f0, short* out, int max)
{
    if (!v || n <= 0) return -1;
    v->feed.names = names;
    v->feed.lengths = lengths;
    v->feed.f0 = f0;
    v->feed.n = n;
    v->feed.i = 0;
    v->feed.tail = 0;
    reset_MBR2(v->mb);
    int got = 0;
    while (got < max) {
        const int r = readtype_MBR2(v->mb, out + got, max - got < 1024 ? max - got : 1024, LIN16);
        if (r <= 0) break;
        got += r;
    }
    resetError_MBR2();
    return got;
}
