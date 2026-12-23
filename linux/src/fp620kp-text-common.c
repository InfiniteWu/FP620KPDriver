/*
 * fp620kp-text-common.c - shared built-in-font boundary check and ESC/P2K text
 *
 * Use iconv's GB18030 converter instead of shipping a 20k-entry table; a
 * character is accepted exactly when its GB18030 encoding is 1 or 2 bytes.
 * Any character whose GB18030 encoding is 4 bytes (CJK extensions, emoji,
 * half-width katakana, and so on) is rejected because the printer's built-in
 * font mode corrupts the rest of the line when it receives such a sequence.
 *
 * Copyright (C) 2026
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 */

#define _POSIX_C_SOURCE 200809L

#include "fp620kp-text.h"

#include <errno.h>
#include <iconv.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/*
 * 'fp620kp_text_result_init()' - Clear a result structure.
 */

void
fp620kp_text_result_init(struct fp620kp_text_result *res)
{
  memset(res, 0, sizeof(*res));
  res->line = 1;
}

/*
 * 'decode_utf8()' - Decode one strictly valid UTF-8 code point.
 *
 * Returns 1 on success with *cp and *clen filled in, or 0 on invalid,
 * truncated, overlong, surrogate or out-of-range input.
 */

static int
decode_utf8(const unsigned char *p, size_t avail, uint32_t *cp, size_t *clen)
{
  unsigned char b0;
  uint32_t v;

  if (avail == 0)
    return 0;

  b0 = p[0];

  if (b0 < 0x80)
  {
    *cp = b0;
    *clen = 1;
    return 1;
  }

  if (b0 >= 0xc2 && b0 <= 0xdf)
  {
    if (avail < 2 || (p[1] & 0xc0) != 0x80)
      return 0;

    v = ((uint32_t)(b0 & 0x1f) << 6) | (uint32_t)(p[1] & 0x3f);
    *cp = v;
    *clen = 2;
    return 1;
  }

  if (b0 >= 0xe0 && b0 <= 0xef)
  {
    unsigned char lo = 0x80, hi = 0xbf;

    if (avail < 3 || (p[2] & 0xc0) != 0x80)
      return 0;

    if (b0 == 0xe0)
      lo = 0xa0;			/* no overlong 3-byte sequences */
    else if (b0 == 0xed)
      hi = 0x9f;			/* no UTF-16 surrogate code points */

    if (p[1] < lo || p[1] > hi || (p[2] & 0xc0) != 0x80)
      return 0;

    v = ((uint32_t)(b0 & 0x0f) << 12) |
        ((uint32_t)(p[1] & 0x3f) << 6) |
        (uint32_t)(p[2] & 0x3f);
    *cp = v;
    *clen = 3;
    return 1;
  }

  if (b0 >= 0xf0 && b0 <= 0xf4)
  {
    unsigned char lo = 0x80, hi = 0xbf;

    if (avail < 4 || (p[2] & 0xc0) != 0x80 || (p[3] & 0xc0) != 0x80)
      return 0;

    if (b0 == 0xf0)
      lo = 0x90;			/* no overlong 4-byte sequences */
    else if (b0 == 0xf4)
      hi = 0x8f;			/* no code points above U+10FFFF */

    if (p[1] < lo || p[1] > hi)
      return 0;

    v = ((uint32_t)(b0 & 0x07) << 18) |
        ((uint32_t)(p[1] & 0x3f) << 12) |
        ((uint32_t)(p[2] & 0x3f) << 6) |
        (uint32_t)(p[3] & 0x3f);
    *cp = v;
    *clen = 4;
    return 1;
  }

  return 0;
}

/*
 * 'encode_gb18030()' - Encode one UTF-8 code point to GB18030.
 *
 * Returns 1 on success with *outlen set to 1..4, or 0 if iconv cannot map
 * the code point.  The conversion descriptor is reset after each character
 * because the UTF-8 and GB18030 converters are stateless.
 */

static int
encode_gb18030(iconv_t cd, const unsigned char *utf8, size_t len,
               unsigned char *out, int *outlen)
{
  char		inbuf[8];
  char		*inptr = inbuf;
  size_t	inleft = len;
  char		outbuf[8];
  char		*outptr = outbuf;
  size_t	outleft = sizeof(outbuf);
  size_t	rc;

  if (len > sizeof(inbuf))
    return 0;

  memcpy(inbuf, utf8, len);

  errno = 0;
  rc = iconv(cd, &inptr, &inleft, &outptr, &outleft);
  iconv(cd, NULL, NULL, NULL, NULL);

  if (rc == (size_t)-1 || inleft != 0)
    return 0;

  *outlen = (int)(sizeof(outbuf) - outleft);
  if (*outlen < 1 || *outlen > 4)
    return 0;

  memcpy(out, outbuf, (size_t)*outlen);
  return 1;
}

/*
 * 'append_text()' - Append formatted text to a bounded buffer.
 */

static size_t
append_text(char *buf, size_t bufsize, size_t used, const char *fmt, ...)
{
  va_list	ap;
  int		n;

  if (used >= bufsize)
    return used;

  va_start(ap, fmt);
  n = vsnprintf(buf + used, bufsize - used, fmt, ap);
  va_end(ap);

  if (n < 0)
    return used;

  used += (size_t)n;
  if (used >= bufsize)
    used = bufsize - 1;

  return used;
}

/*
 * 'set_error()' - Record the reason a text cannot use built-in font mode.
 */

static void
set_error(struct fp620kp_text_result *res, const unsigned char *data,
          size_t size, size_t pos, size_t badlen, uint32_t cp, int cp_valid,
          const unsigned char *gb, int gb_len, const char *fmt, ...)
{
  char		base[256];
  va_list	ap;
  size_t	used = 0;
  size_t	i;

  va_start(ap, fmt);
  vsnprintf(base, sizeof(base), fmt, ap);
  va_end(ap);

  res->ok = 0;
  res->offset = (unsigned long)pos + 1;
  res->codepoint = cp;
  res->codepoint_valid = cp_valid;
  res->utf8_len = (int)(badlen > sizeof(res->utf8_bytes) ?
                        sizeof(res->utf8_bytes) : badlen);
  for (i = 0; i < (size_t)res->utf8_len; i ++)
  {
    if (pos + i < size)
      res->utf8_bytes[i] = data[pos + i];
    else
      res->utf8_bytes[i] = 0;
  }

  res->gb_len = gb_len;
  if (gb && gb_len > 0)
  {
    if (gb_len > (int)sizeof(res->gb_bytes))
      res->gb_len = (int)sizeof(res->gb_bytes);
    memcpy(res->gb_bytes, gb, (size_t)res->gb_len);
  }

  res->reason[0] = '\0';

  if (cp_valid)
    used = append_text(res->reason, sizeof(res->reason), used,
                       "%s (line %lu, column %lu, byte %lu, U+%04X, UTF-8",
                       base, res->line, res->column + 1, res->offset,
                       (unsigned int)cp);
  else
    used = append_text(res->reason, sizeof(res->reason), used,
                       "%s (line %lu, column %lu, byte %lu, UTF-8",
                       base, res->line, res->column + 1, res->offset);

  for (i = 0; i < (size_t)res->utf8_len; i ++)
    used = append_text(res->reason, sizeof(res->reason), used, " %02X",
                       (unsigned int)res->utf8_bytes[i]);

  append_text(res->reason, sizeof(res->reason), used, ")");
}

/*
 * 'fp620kp_text_validate()' - Check whether text can use built-in fonts.
 *
 * Accepts printable ASCII, CR/LF/TAB/FF, and characters whose GB18030
 * encoding is exactly 1 or 2 bytes.  Everything else is rejected with a
 * reason including the line, display column and byte offset.
 */

int
fp620kp_text_validate(const unsigned char *data, size_t size,
                      struct fp620kp_text_result *res)
{
  iconv_t	cd;
  size_t	pos = 0;
  int		last_was_cr = 0;

  fp620kp_text_result_init(res);

  if (size >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf)
    pos = 3;

  cd = iconv_open("GB18030", "UTF-8");
  if (cd == (iconv_t)-1)
  {
    snprintf(res->reason, sizeof(res->reason),
             "cannot initialize GB18030 conversion: %s", strerror(errno));
    return 0;
  }

  while (pos < size)
  {
    uint32_t	cp = 0;
    size_t	clen = 0;
    size_t	start = pos;
    unsigned char gb[4];
    int		glen = 0;

    if (!decode_utf8(data + pos, size - pos, &cp, &clen))
    {
      set_error(res, data, size, pos, size - pos, 0, 0, NULL, 0,
                "invalid UTF-8 byte sequence");
      iconv_close(cd);
      return 0;
    }

    if (cp == '\r')
    {
      res->chars ++;
      res->line_breaks ++;
      res->line ++;
      res->column = 0;
      last_was_cr = 1;
      pos += clen;
      continue;
    }

    if (cp == '\n')
    {
      res->chars ++;
      if (!last_was_cr)
      {
        res->line_breaks ++;
        res->line ++;
      }
      res->column = 0;
      last_was_cr = 0;
      pos += clen;
      continue;
    }

    last_was_cr = 0;

    if (cp == '\f')
    {
      res->chars ++;
      res->form_feeds ++;
      res->column = 0;
      pos += clen;
      continue;
    }

    if (cp == '\t')
    {
      res->chars ++;
      res->column += 8 - (res->column % 8);
      pos += clen;
      continue;
    }

    if (cp < 0x20 || cp == 0x7f || (cp >= 0x80 && cp <= 0x9f))
    {
      set_error(res, data, size, start, clen, cp, 1, NULL, 0,
                "control character U+%04X is not supported in built-in font mode",
                (unsigned int)cp);
      iconv_close(cd);
      return 0;
    }

    if (cp < 0x80)
    {
      res->chars ++;
      res->ascii_chars ++;
      res->column += 1;
      pos += clen;
      continue;
    }

    if (!encode_gb18030(cd, data + start, clen, gb, &glen))
    {
      set_error(res, data, size, start, clen, cp, 1, NULL, 0,
                "character cannot be encoded in GB18030");
      iconv_close(cd);
      return 0;
    }

    if (glen == 4)
    {
      set_error(res, data, size, start, clen, cp, 1, gb, glen,
                "character needs a 4-byte GB18030 encoding; built-in font "
                "mode supports only ASCII and 1/2-byte GB18030 characters");
      iconv_close(cd);
      return 0;
    }

    if (glen != 1 && glen != 2)
    {
      set_error(res, data, size, start, clen, cp, 1, gb, glen,
                "character needs a %d-byte GB18030 encoding; built-in font "
                "mode supports only ASCII and 1/2-byte GB18030 characters",
                glen);
      iconv_close(cd);
      return 0;
    }

    res->chars ++;
    res->double_byte_chars ++;
    res->column += 2;
    pos += clen;
  }

  iconv_close(cd);
  res->ok = 1;
  res->reason[0] = '\0';
  return 1;
}

/*
 * 'fp620kp_text_emit()' - Validate text and write the ESC/P2K text stream.
 *
 * The stream starts with ESC @, ESC U n, ESC 2, ESC x 1 and FS &, followed by
 * GB18030-encoded characters.  Line breaks are normalized to CRLF, tabs are
 * expanded to 8-column stops (2 columns per double-byte character), FF starts
 * a new page, and the output ends with FF (if not already present) and ESC @.
 * Empty or BOM-only input produces no bytes at all.
 *
 * Returns 1 on success (including empty input), 0 on invalid text or a
 * write error.
 */

int
fp620kp_text_emit(const unsigned char *data, size_t size, FILE *out,
                  struct fp620kp_text_result *res, int unidirectional)
{
  iconv_t	cd;
  size_t	pos = 0;
  unsigned long	column = 0;
  int		last_ff = 0;

  if (!fp620kp_text_validate(data, size, res))
    return 0;

  if (res->chars == 0)
    return 1;

  if (size >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf)
    pos = 3;

  cd = iconv_open("GB18030", "UTF-8");
  if (cd == (iconv_t)-1)
  {
    snprintf(res->reason, sizeof(res->reason),
             "cannot initialize GB18030 conversion: %s", strerror(errno));
    return 0;
  }

  /* ESC @, ESC U n, ESC 2, ESC x 1, FS & */
  fputs("\033@", out);
  fputc(0x1b, out);
  fputc('U', out);
  fputc(unidirectional ? 1 : 0, out);
  fputs("\0332\033x\001\034&", out);

  while (pos < size)
  {
    uint32_t	cp = 0;
    size_t	clen = 0;
    unsigned char gb[4];
    int		glen = 0;

    if (!decode_utf8(data + pos, size - pos, &cp, &clen))
      break;			/* already validated above */

    if (cp == '\r')
    {
      fputs("\r\n", out);
      pos += clen;
      if (pos < size && data[pos] == '\n')
        pos ++;
      column = 0;
      last_ff = 0;
      continue;
    }

    if (cp == '\n')
    {
      fputs("\r\n", out);
      pos += clen;
      column = 0;
      last_ff = 0;
      continue;
    }

    if (cp == '\f')
    {
      if (column > 0)
        fputc('\r', out);
      fputc('\f', out);
      column = 0;
      last_ff = 1;
      pos += clen;
      continue;
    }

    if (cp == '\t')
    {
      unsigned long spaces = 8 - (column % 8);
      unsigned long i;

      for (i = 0; i < spaces; i ++)
        fputc(' ', out);
      column += spaces;
      last_ff = 0;
      pos += clen;
      continue;
    }

    if (cp < 0x80)
    {
      fputc((int)cp, out);
      column += 1;
      last_ff = 0;
      pos += clen;
      continue;
    }

    if (!encode_gb18030(cd, data + pos, clen, gb, &glen) ||
        (glen != 1 && glen != 2))
      break;			/* already validated above */

    fwrite(gb, 1, (size_t)glen, out);
    column += 2;
    last_ff = 0;
    pos += clen;
  }

  iconv_close(cd);

  if (!last_ff)
  {
    if (column > 0)
      fputc('\r', out);
    fputc('\f', out);
  }

  fputs("\033@", out);

  return ferror(out) ? 0 : 1;
}
