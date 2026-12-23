/*
 * fp620kp-text.h - shared built-in-font boundary check and ESC/P2K text output
 *
 * The FP-620K+ has built-in character fonts, but only part of Unicode can be
 * sent safely in character mode.  Both the texttofp620kp filter and the
 * fp620kp-text command use this module so that they always agree on the
 * character boundary and on the byte stream sent to the printer.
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

#ifndef FP620KP_TEXT_H
#define FP620KP_TEXT_H

#include <stdint.h>
#include <stdio.h>

#define FP620KP_TEXT_REASON_LEN 512

struct fp620kp_text_result
{
  int		ok;			/* 1 if safe for built-in character mode */
  unsigned long	chars;			/* Unicode code points (without BOM) */
  unsigned long	ascii_chars;		/* printable 1-byte GB18030 chars */
  unsigned long	double_byte_chars;	/* 2-byte GB18030 chars */
  unsigned long	line_breaks;		/* normalized line breaks */
  unsigned long	form_feeds;		/* explicit FF characters */
  unsigned long	line;			/* position of offending character */
  unsigned long	column;			/* 0-based display column */
  unsigned long	offset;			/* 1-based byte offset in input */
  uint32_t	codepoint;		/* offending Unicode code point */
  int		codepoint_valid;	/* 0 for invalid UTF-8 */
  unsigned char	utf8_bytes[4];		/* offending UTF-8 bytes */
  int		utf8_len;
  unsigned char	gb_bytes[4];		/* offending GB18030 bytes */
  int		gb_len;
  char		reason[FP620KP_TEXT_REASON_LEN];
};

void fp620kp_text_result_init(struct fp620kp_text_result *res);
int fp620kp_text_validate(const unsigned char *data, size_t size,
                          struct fp620kp_text_result *res);
int fp620kp_text_emit(const unsigned char *data, size_t size, FILE *out,
                      struct fp620kp_text_result *res, int unidirectional);

#endif /* FP620KP_TEXT_H */
