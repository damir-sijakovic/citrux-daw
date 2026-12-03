#ifndef CITRUX_MBROLA_GLUE_H
#define CITRUX_MBROLA_GLUE_H
/* A small C face for the MBROLA diphone synthesizer (vendor/MBROLA-master, AGPL-3.0): its own
 * headers redefine bool, so the rest of the program only sees these plain functions.
 * One MbVoice = one voice database + one synthesis engine; not thread safe (one user at a time). */
#ifdef __cplusplus
extern "C" {
#endif

typedef struct MbVoice MbVoice;

/* Loads a voice database (e.g. .../voices/us1/us1). NULL on failure, the reason in err. */
MbVoice* mbv_open(const char* path, char* err, int errlen);
void mbv_close(MbVoice* v);
int mbv_rate(const MbVoice* v);                     /* its sample rate (16000 mostly) */
int mbv_has(const MbVoice* v, const char* phoneme); /* the voice knows this phoneme */
int mbv_phonemes(const MbVoice* v, char* out, int len); /* "a b c ..." (space separated) */
/* Synthesizes n phonemes (names, lengths in ms) at a steady pitch f0 (Hz) into out (16-bit),
 * at most max samples. Returns the number of samples, < 0 on error. */
int mbv_synth(MbVoice* v, const char* const* names, const float* lengths, int n, float f0, short* out, int max);

#ifdef __cplusplus
}
#endif
#endif
