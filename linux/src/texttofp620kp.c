/*
 * texttofp620kp.c - CUPS text/plain filter for the Jolimark FP-620K+
 *
 * The FP-620K+ has built-in character fonts, but only part of Unicode can be
 * sent safely in character mode.  This filter validates UTF-8 text against
 * the boundary implemented in fp620kp-text-common.c and, when every character
 * is printable in character mode, emits ESC/P2K text directly.  Otherwise it
 * logs a warning and falls back to the existing raster graphics pipeline by
 * running cupsfilter with the graphics PPD; the resulting ESC/P2K graphics
 * stream is written to standard output unchanged, so the job still prints
 * without interruption.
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
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef FP620K_PPDDIR
#define FP620K_PPDDIR "/usr/share/cups/model"
#endif

#define FILTER_NAME "texttofp620kp"

/*
 * 'get_option()' - Return the value of a job option, or NULL.
 */

static const char *
get_option(const char *options, const char *name)
{
  static char	value[256];
  size_t	namelen = strlen(name);
  const char	*p = options;

  if (!options)
    return NULL;

  while (p && *p)
  {
    while (*p == ' ')
      p ++;

    if (!strncmp(p, name, namelen) && p[namelen] == '=')
    {
      const char	*start = p + namelen + 1;
      size_t		i = 0;

      while (*start && *start != ' ' && i < sizeof(value) - 1)
        value[i ++] = *start ++;

      value[i] = '\0';
      return value;
    }

    p = strchr(p, ' ');
  }

  return NULL;
}

/*
 * 'env_enabled()' - Return 1 if an environment variable is set and not "0".
 */

static int
env_enabled(const char *name)
{
  const char *value = getenv(name);

  return value && *value && strcmp(value, "0") != 0;
}

/*
 * 'read_fd()' - Read all bytes from a file descriptor into a buffer.
 */

static int
read_fd(int fd, unsigned char **out, size_t *outlen)
{
  size_t	cap = 0, len = 0;
  unsigned char	*buf = NULL;
  unsigned char	tmp[65536];

  for (;;)
  {
    ssize_t n = read(fd, tmp, sizeof(tmp));

    if (n < 0)
    {
      if (errno == EINTR)
        continue;

      {
        int saved = errno;

        free(buf);
        errno = saved;
      }
      return 0;
    }

    if (n == 0)
      break;

    if (len + (size_t)n > cap)
    {
      size_t		newcap = cap ? cap * 2 : 65536;
      unsigned char	*newbuf;

      while (newcap < len + (size_t)n)
        newcap *= 2;

      if ((newbuf = realloc(buf, newcap)) == NULL)
      {
        free(buf);
        return 0;
      }

      buf = newbuf;
      cap = newcap;
    }

    memcpy(buf + len, tmp, (size_t)n);
    len += (size_t)n;
  }

  *out = buf;
  *outlen = len;
  return 1;
}

/*
 * 'create_temp()' - Create a unique temporary file under TMPDIR or /tmp.
 */

static int
create_temp(const char *prefix, char *path, size_t path_size, int *fd_out)
{
  const char	*tmpdir = getenv("TMPDIR");
  int		n;
  int		fd;

  if (!tmpdir || !*tmpdir)
    tmpdir = "/tmp";

  n = snprintf(path, path_size, "%s/%s-XXXXXX", tmpdir, prefix);
  if (n < 0 || (size_t)n >= path_size)
  {
    errno = ENAMETOOLONG;
    return -1;
  }

  if ((fd = mkstemp(path)) < 0)
    return -1;

  *fd_out = fd;
  return 0;
}

/*
 * 'write_all()' - Write all bytes to a file descriptor.
 */

static int
write_all(int fd, const unsigned char *buf, size_t len)
{
  while (len > 0)
  {
    ssize_t n = write(fd, buf, len);

    if (n < 0)
    {
      if (errno == EINTR)
        continue;
      return -1;
    }

    buf += n;
    len -= (size_t)n;
  }

  return 0;
}

/*
 * 'dump_log()' - Copy a captured child log to standard error.
 */

static void
dump_log(int fd)
{
  char		buf[4096];
  ssize_t	n;

  if (lseek(fd, 0, SEEK_SET) < 0)
    return;

  while ((n = read(fd, buf, sizeof(buf))) > 0)
    fwrite(buf, 1, (size_t)n, stderr);

  fflush(stderr);
}

/*
 * 'run_fallback()' - Run cupsfilter with the graphics PPD.
 *
 * The text input is staged in a temporary file and converted through the
 * graphics PPD's normal chain (texttopdf -> pdftopdf -> gstoraster ->
 * rastertofp620kp).  cupsfilter's stdout is our stdout, so the ESC/P2K
 * raster stream is passed through unchanged.  Its stderr is captured and
 * only shown on failure or when FP620K_TEXT_DEBUG / CUPS_FILTER_VERBOSE is set.
 */

static int
run_fallback(const unsigned char *data, size_t size, const char *user,
             const char *title, const char *copies, const char *options,
             const char *ppd)
{
  const char	*envcmd = getenv("FP620K_CUPSFILTER");
  int		explicit_cmd = envcmd && *envcmd;
  const char	*cmd = explicit_cmd ? envcmd : "cupsfilter";
  int		debug = env_enabled("FP620K_TEXT_DEBUG") ||
                        env_enabled("CUPS_FILTER_VERBOSE");
  char		input_path[4096] = "";
  char		log_path[4096] = "";
  int		input_fd = -1;
  int		log_fd = -1;
  char		*optcopy = NULL;
  char		**tokens = NULL;
  char		**args = NULL;
  int		ntokens = 0;
  int		nargs = 0;
  int		i;
  pid_t		pid;
  int		status = 0;
  int		rc = -1;

  if (access(ppd, R_OK) != 0)
  {
    fprintf(stderr, "ERROR: " FILTER_NAME ": graphics fallback PPD %s: %s\n",
            ppd, strerror(errno));
    return -1;
  }

  if (create_temp("fp620kp-text-in", input_path, sizeof(input_path),
                  &input_fd) < 0)
  {
    fprintf(stderr, "ERROR: " FILTER_NAME ": cannot create fallback input "
            "file: %s\n", strerror(errno));
    return -1;
  }

  if (write_all(input_fd, data, size) < 0)
  {
    fprintf(stderr, "ERROR: " FILTER_NAME ": cannot write fallback input: "
            "%s\n", strerror(errno));
    goto cleanup;
  }

  if (close(input_fd) < 0)
  {
    fprintf(stderr, "ERROR: " FILTER_NAME ": cannot close fallback input: "
            "%s\n", strerror(errno));
    input_fd = -1;
    goto cleanup;
  }
  input_fd = -1;

  if (create_temp("fp620kp-text-log", log_path, sizeof(log_path),
                  &log_fd) < 0)
  {
    fprintf(stderr, "ERROR: " FILTER_NAME ": cannot create fallback log "
            "file: %s\n", strerror(errno));
    goto cleanup;
  }

  if ((optcopy = strdup(options ? options : "")) == NULL)
  {
    fprintf(stderr, "ERROR: " FILTER_NAME ": out of memory\n");
    goto cleanup;
  }

  {
    char	*save = NULL;
    char	*tok = strtok_r(optcopy, " \t\r\n", &save);

    while (tok)
    {
      char	**newtokens = realloc(tokens,
                                     (size_t)(ntokens + 1) * sizeof(*tokens));

      if (!newtokens)
      {
        fprintf(stderr, "ERROR: " FILTER_NAME ": out of memory\n");
        goto cleanup;
      }

      tokens = newtokens;
      tokens[ntokens ++] = tok;
      tok = strtok_r(NULL, " \t\r\n", &save);
    }
  }

  if ((args = calloc((size_t)(16 + ntokens * 2), sizeof(*args))) == NULL)
  {
    fprintf(stderr, "ERROR: " FILTER_NAME ": out of memory\n");
    goto cleanup;
  }

  args[nargs ++] = (char *)cmd;
  args[nargs ++] = (char *)"-p";
  args[nargs ++] = (char *)ppd;
  args[nargs ++] = (char *)"-e";
  args[nargs ++] = (char *)"-i";
  args[nargs ++] = (char *)"text/plain";
  args[nargs ++] = (char *)"-m";
  args[nargs ++] = (char *)"printer/fp620kp";

  if (user && *user)
  {
    args[nargs ++] = (char *)"-U";
    args[nargs ++] = (char *)user;
  }

  if (title && *title)
  {
    args[nargs ++] = (char *)"-t";
    args[nargs ++] = (char *)title;
  }

  if (copies && *copies)
  {
    args[nargs ++] = (char *)"-n";
    args[nargs ++] = (char *)copies;
  }

  for (i = 0; i < ntokens; i ++)
  {
    args[nargs ++] = (char *)"-o";
    args[nargs ++] = tokens[i];
  }

  args[nargs ++] = input_path;
  args[nargs] = NULL;

  if (debug)
  {
    fprintf(stderr, "DEBUG: " FILTER_NAME ": fallback:");
    for (i = 0; args[i]; i ++)
      fprintf(stderr, " \"%s\"", args[i]);
    fprintf(stderr, "\n");
  }

  fflush(stdout);
  fflush(stderr);

  pid = fork();
  if (pid < 0)
  {
    fprintf(stderr, "ERROR: " FILTER_NAME ": fork failed: %s\n",
            strerror(errno));
    goto cleanup;
  }

  if (pid == 0)
  {
    struct sigaction sa;

    if (dup2(log_fd, STDERR_FILENO) < 0)
      _exit(126);
    if (log_fd != STDERR_FILENO)
      close(log_fd);

    /* Ignored signal dispositions survive exec; restore the default. */
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = SIG_DFL;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGPIPE, &sa, NULL);

    execvp(cmd, args);

    {
      int saved_errno = errno;

      if (!explicit_cmd)
      {
        static const char *const paths[] =
        {
          "/usr/sbin/cupsfilter",
          "/usr/bin/cupsfilter"
        };
        size_t p;

        for (p = 0; p < sizeof(paths) / sizeof(paths[0]); p ++)
        {
          args[0] = (char *)paths[p];
          execv(paths[p], args);
          saved_errno = errno;
        }
      }

      fprintf(stderr, "ERROR: " FILTER_NAME ": cannot execute %s: %s\n",
              cmd, strerror(saved_errno));
      fflush(stderr);
    }

    _exit(127);
  }

  for (;;)
  {
    pid_t w = waitpid(pid, &status, 0);

    if (w < 0 && errno == EINTR)
      continue;

    if (w < 0)
    {
      fprintf(stderr, "ERROR: " FILTER_NAME ": graphics fallback failed: "
              "waitpid: %s\n", strerror(errno));
      goto cleanup;
    }

    break;
  }

  if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
  {
    if (debug)
      dump_log(log_fd);
    rc = 0;
  }
  else
  {
    fprintf(stderr, "ERROR: " FILTER_NAME ": graphics fallback log:\n");
    dump_log(log_fd);

    if (WIFSIGNALED(status))
      fprintf(stderr, "ERROR: " FILTER_NAME ": graphics fallback killed by "
              "signal %d\n", WTERMSIG(status));
    else if (WIFEXITED(status))
      fprintf(stderr, "ERROR: " FILTER_NAME ": graphics fallback exited with "
              "status %d\n", WEXITSTATUS(status));
    else
      fprintf(stderr, "ERROR: " FILTER_NAME ": graphics fallback failed "
              "with unexpected status 0x%x\n", status);
  }

cleanup:
  if (input_fd >= 0)
    close(input_fd);
  if (log_fd >= 0)
    close(log_fd);
  if (input_path[0])
    unlink(input_path);
  if (log_path[0])
    unlink(log_path);
  free(args);
  free(tokens);
  free(optcopy);

  return rc;
}

/*
 * 'main()' - Standard CUPS filter entry point.
 */

int
main(int argc, char *argv[])
{
  const char	*user;
  const char	*title;
  const char	*copies;
  const char	*options;
  const char	*filename;
  const char	*ppd = getenv("FP620K_FALLBACK_PPD");
  int		unidirectional = 1;
  int		fd = STDIN_FILENO;
  unsigned char	*data = NULL;
  size_t	size = 0;
  struct fp620kp_text_result res;

  if (argc < 6)
  {
    fprintf(stderr, "ERROR: " FILTER_NAME ": expected CUPS filter arguments "
            "(job user title copies options [file])\n");
    return 1;
  }

  user    = argv[2];
  title   = argv[3];
  copies  = argv[4];
  options = argv[5];
  filename = argc > 6 ? argv[6] : NULL;

  if (filename && strcmp(filename, "-") != 0)
  {
    if ((fd = open(filename, O_RDONLY)) < 0)
    {
      fprintf(stderr, "ERROR: " FILTER_NAME ": cannot open %s: %s\n",
              filename, strerror(errno));
      return 1;
    }
  }

  if (!read_fd(fd, &data, &size))
  {
    fprintf(stderr, "ERROR: " FILTER_NAME ": cannot read input: %s\n",
            strerror(errno));
    if (fd != STDIN_FILENO)
      close(fd);
    return 1;
  }

  if (fd != STDIN_FILENO)
    close(fd);

  {
    const char *direction = get_option(options, "PrintDirection");

    if (direction)
      unidirectional = strcmp(direction, "Bidirectional") != 0 &&
                       strcmp(direction, "0") != 0;
    else
    {
      const char *uni = get_option(options, "fp620k-unidirectional");

      unidirectional = !uni || strtod(uni, NULL) != 0.0;
    }
  }

  if (!fp620kp_text_validate(data, size, &res))
  {
    int rc;

    fprintf(stderr, "WARNING: " FILTER_NAME ": built-in font mode cannot "
            "print this text: %s; falling back to raster graphics\n",
            res.reason);
    fflush(stderr);

    if (!ppd || !*ppd)
      ppd = FP620K_PPDDIR "/jolimark-fp620kp.ppd";

    rc = run_fallback(data, size, user, title, copies, options, ppd);
    free(data);

    if (rc == 0)
    {
      fprintf(stderr, "INFO: " FILTER_NAME ": printed via raster graphics "
              "fallback\n");
      return 0;
    }

    return 1;
  }

  if (!fp620kp_text_emit(data, size, stdout, &res, unidirectional))
  {
    fprintf(stderr, "ERROR: " FILTER_NAME ": failed to emit built-in font "
            "output\n");
    free(data);
    return 1;
  }

  if (fflush(stdout) != 0)
  {
    fprintf(stderr, "ERROR: " FILTER_NAME ": write error on standard output: "
            "%s\n", strerror(errno));
    free(data);
    return 1;
  }

  fprintf(stderr, "INFO: " FILTER_NAME ": printed with built-in fonts "
          "(%lu characters: %lu ASCII, %lu two-byte GB18030, %lu line breaks, "
          "%lu form feeds)\n",
          res.chars, res.ascii_chars, res.double_byte_chars,
          res.line_breaks, res.form_feeds);

  free(data);
  return 0;
}
