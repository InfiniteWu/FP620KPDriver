/*
 * fp620kp-text.c - validate or preview the Jolimark FP-620K+ built-in font
 *
 * Reads UTF-8 text and reports whether it can be printed with the printer's
 * built-in character fonts, using the same module and boundary rules as the
 * texttofp620kp CUPS filter.  With --emit, writes the exact ESC/P2K stream the
 * filter would send to the printer.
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

#define _GNU_SOURCE

#include "fp620kp-text.h"

#include <errno.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CLI_NAME    "fp620kp-text"
#define CLI_VERSION "0.1.2"

static void
usage(FILE *fp)
{
  fprintf(fp,
          "Usage: " CLI_NAME " [--check|--emit] [--verbose] [file ...]\n"
          "\n"
          "Validate UTF-8 text or preview the ESC/P2K stream for the Jolimark\n"
          "FP-620K+ built-in character fonts.  With no file, or with '-', read\n"
          "standard input.\n"
          "\n"
          "Accepted in built-in font mode: printable ASCII, CR, LF, TAB, FF, and\n"
          "characters whose GB18030 encoding is 1 or 2 bytes.  Invalid UTF-8,\n"
          "control characters and every 4-byte GB18030 character require the\n"
          "raster graphics fallback.\n"
          "\n"
          "Options:\n"
          "  --check       Report whether each input can use built-in fonts (default)\n"
          "  --emit        Write the ESC/P2K character stream to standard output\n"
          "  -v, --verbose Print statistics for emitted input to standard error\n"
          "  -h, --help    Show this help\n"
          "  -V, --version Show version\n"
          "\n"
          "Exit status: 0 if the input can use built-in fonts, 1 if it needs the\n"
          "graphics fallback or could not be read, 2 on usage errors.\n");
}

/*
 * 'read_stream()' - Read all bytes from a stream into a malloc'd buffer.
 */

static int
read_stream(FILE *fp, unsigned char **out, size_t *outlen)
{
  size_t	cap = 0, len = 0;
  unsigned char	*buf = NULL;
  unsigned char	tmp[65536];

  for (;;)
  {
    size_t	n = fread(tmp, 1, sizeof(tmp), fp);

    if (n > 0)
    {
      if (len + n > cap)
      {
        size_t		newcap = cap ? cap * 2 : 65536;
        unsigned char	*newbuf;

        while (newcap < len + n)
          newcap *= 2;

        if ((newbuf = realloc(buf, newcap)) == NULL)
        {
          free(buf);
          return 0;
        }

        buf = newbuf;
        cap = newcap;
      }

      memcpy(buf + len, tmp, n);
      len += n;
    }

    if (n < sizeof(tmp))
    {
      if (ferror(fp))
      {
        free(buf);
        return 0;
      }
      break;
    }
  }

  *out = buf;
  *outlen = len;
  return 1;
}

static void
print_ok(FILE *fp, const char *label, const struct fp620kp_text_result *res)
{
  fprintf(fp,
          "%s: OK: built-in font mode: %lu characters (%lu ASCII, "
          "%lu two-byte GB18030), %lu line breaks, %lu form feeds\n",
          label, res->chars, res->ascii_chars, res->double_byte_chars,
          res->line_breaks, res->form_feeds);
}

int
main(int argc, char *argv[])
{
  enum { MODE_CHECK, MODE_EMIT } mode = MODE_CHECK;
  int		verbose = 0;
  int		status = 0;
  int		c;
  int		i;
  int		file_start;
  static const struct option longopts[] =
  {
    { "check",   no_argument,       NULL, 'c' },
    { "emit",    no_argument,       NULL, 'e' },
    { "verbose", no_argument,       NULL, 'v' },
    { "help",    no_argument,       NULL, 'h' },
    { "version", no_argument,       NULL, 'V' },
    { NULL,      0,                 NULL, 0   }
  };

  opterr = 0;
  while ((c = getopt_long(argc, argv, "cevhV", longopts, NULL)) != -1)
  {
    switch (c)
    {
      case 'c' :
	  mode = MODE_CHECK;
	  break;
      case 'e' :
	  mode = MODE_EMIT;
	  break;
      case 'v' :
	  verbose = 1;
	  break;
      case 'h' :
	  usage(stdout);
	  return 0;
      case 'V' :
	  printf(CLI_NAME " " CLI_VERSION "\n");
	  return 0;
      default :
	  fprintf(stderr, CLI_NAME ": unknown option\n");
	  usage(stderr);
	  return 2;
    }
  }

  file_start = optind;
  if (file_start >= argc)
  {
    static char	*dash[] = { (char *)"-", NULL };
    argv = dash;
    argc = 1;
    file_start = 0;
  }

  for (i = file_start; i < argc; i ++)
  {
    const char			*path = argv[i];
    const char			*label = strcmp(path, "-") == 0 ? "(stdin)" : path;
    FILE			*fp = stdin;
    unsigned char		*data = NULL;
    size_t			size = 0;
    struct fp620kp_text_result	res;

    if (strcmp(path, "-") != 0)
    {
      if ((fp = fopen(path, "rb")) == NULL)
      {
        fprintf(stderr, CLI_NAME ": cannot open %s: %s\n", path,
                strerror(errno));
        status = 1;
        if (mode == MODE_EMIT)
          break;
        continue;
      }
    }

    if (!read_stream(fp, &data, &size))
    {
      fprintf(stderr, CLI_NAME ": cannot read %s: %s\n", label,
              strerror(errno));
      if (fp != stdin)
        fclose(fp);
      status = 1;
      if (mode == MODE_EMIT)
        break;
      continue;
    }

    if (fp != stdin)
      fclose(fp);

    if (!fp620kp_text_validate(data, size, &res))
    {
      FILE *dest = mode == MODE_EMIT ? stderr : stdout;

      fprintf(dest, "%s: FALLBACK: %s\n", label, res.reason);
      fflush(dest);
      free(data);
      status = 1;
      if (mode == MODE_EMIT)
        break;
      continue;
    }

    if (mode == MODE_CHECK)
    {
      print_ok(stdout, label, &res);
    }
    else
    {
      if (!fp620kp_text_emit(data, size, stdout, &res, 1))
      {
        fprintf(stderr, CLI_NAME ": cannot write %s output: %s\n", label,
                strerror(errno));
        free(data);
        status = 1;
        break;
      }

      if (verbose)
        print_ok(stderr, label, &res);
    }

    free(data);
  }

  if (mode == MODE_EMIT && fflush(stdout) != 0)
  {
    fprintf(stderr, CLI_NAME ": write error on standard output: %s\n",
            strerror(errno));
    status = 1;
  }

  return status;
}
