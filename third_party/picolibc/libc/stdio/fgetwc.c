/* Copyright (c) 2002, Joerg Wunsch
   All rights reserved.

   Redistribution and use in source and binary forms, with or without
   modification, are permitted provided that the following conditions are met:

   * Redistributions of source code must retain the above copyright
     notice, this list of conditions and the following disclaimer.
   * Redistributions in binary form must reproduce the above copyright
     notice, this list of conditions and the following disclaimer in
     the documentation and/or other materials provided with the
     distribution.
   * Neither the name of the copyright holders nor the names of
     contributors may be used to endorse or promote products derived
     from this software without specific prior written permission.

  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
  AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
  IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
  ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
  LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
  CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
  SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
  INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
  CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
  ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
  POSSIBILITY OF SUCH DAMAGE.
*/

#include "local-stdio.h"
#include "../stdlib/local.h"
#include "../locale/locale_private.h"

#undef getwc
#undef getwc_unlocked

wint_t
__STDIO_UNLOCKED(getwc)(FILE *stream)
{
    wchar_t    wc = L'\0';
    char       c;
    int        sc;
    __ungetc_t unget;

    stream->flags |= __SWIDE;

    if ((stream->flags & __SRD) == 0)
        return WEOF;

    if ((unget = __atomic_exchange_ungetc(&stream->unget, 0)) != 0)
        return (wint_t)(unget - 1);

    /* A string (swscanf) holds wide characters as they are */
    if (stream->get == __file_wstr_get) {
        char raw[sizeof(wchar_t)];
        for (unsigned i = 0; i < sizeof(wchar_t); i++) {
            sc = stream->get(stream);
            if (sc < 0)
                return WEOF;
            raw[i] = (char)sc;
        }
        memcpy(&wc, raw, sizeof(wchar_t));
        return (wint_t)wc;
    }

    /* A file holds multibyte characters, in the locale's encoding */
    mbstate_t ps = { 0 };
    int       len;
    bool      first = true;
    do {
        sc = stream->get(stream);
        if (sc < 0) {
            /* if != _FDEV_ERR, assume it's _FDEV_EOF */
            stream->flags |= (sc == _FDEV_ERR) ? __SERR : __SEOF;
            if (first || sc == _FDEV_ERR)
                return WEOF;
            goto invalid; /* the file ends inside a character */
        }
        first = false;
        c = (char)sc;
        len = __MBTOWC(&wc, &c, 1, &ps);
    } while (len == -2); /* not complete yet */
    if (len >= 0)
        return (wint_t)wc;

invalid:
    stream->flags |= __SERR;
    errno = EILSEQ;
    return WEOF;
}

#ifdef __STDIO_LOCKING
wint_t
getwc(FILE *stream)
{
    int ret;
    __flockfile(stream);
    ret = getwc_unlocked(stream);
    __funlockfile(stream);
    return ret;
}
#else
#ifdef __strong_reference
__strong_reference(getwc, getwc_unlocked);
#else
wint_t
getwc_unlocked(FILE *stream)
{
    return getwc(stream);
}
#endif
#endif

#ifdef __strong_reference
__strong_reference(getwc, fgetwc);
#else
wint_t
fgetwc(FILE *stream)
{
    return getwc(stream);
}
#endif
