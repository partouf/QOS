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

#undef putwc
#undef putwc_unlocked

wint_t
__STDIO_UNLOCKED(putwc)(wchar_t c, FILE *stream)
{
    stream->flags |= __SWIDE;

    if ((stream->flags & __SWR) == 0)
        return WEOF;

    /*
     * A string (swprintf) holds wide characters, put there as they
     * are; a file holds multibyte characters, in the locale's encoding
     */
    char      mb[sizeof(wchar_t) > MB_LEN_MAX ? sizeof(wchar_t) : MB_LEN_MAX];
    int       len;
    if (stream->put == __file_str_put) {
        memcpy(mb, &c, sizeof(wchar_t));
        len = sizeof(wchar_t);
    } else {
        mbstate_t ps = { 0 };
        len = __WCTOMB(mb, c, &ps);
        if (len < 0) {
            stream->flags |= __SERR;
            errno = EILSEQ;
            return WEOF;
        }
    }

    for (int i = 0; i < len; i++)
        if (stream->put(mb[i], stream) < 0)
            return WEOF;

    return (wint_t)c;
}

#ifdef __STDIO_LOCKING
wint_t
putwc(wchar_t c, FILE *stream)
{
    wint_t ret;
    __flockfile(stream);
    ret = putwc_unlocked(c, stream);
    __funlockfile(stream);
    return ret;
}
#else
#ifdef __strong_reference
__strong_reference(putwc, putwc_unlocked);
#else
wint_t
putwc_unlocked(wchar_t c, FILE *stream)
{
    return putwc(c, stream);
}
#endif
#endif

#ifdef __strong_reference
__strong_reference(putwc, fputwc);
#else
wint_t
fputwc(wchar_t c, FILE *stream)
{
    return putwc(c, stream);
}
#endif
