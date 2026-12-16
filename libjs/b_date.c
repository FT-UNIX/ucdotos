// SPDX-License-Identifier: GPL-2.0-or-later
/* Date. UC.OS has no time zones: local time is UTC. */
#include "jsi.h"
#include <math.h>
#include <stdio.h>
#include <time.h>

#define MS_DAY 86400000.0

double date_now(void) {
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  return (double)ts.tv_sec * 1000.0 + (double)(ts.tv_nsec / 1000000);
}

/* days since 1970-01-01 for a proleptic Gregorian date (month 0-11, any range) */
static double days_from_civil(double y, double m, double d) {
  y += floor(m / 12);
  m = fmod(m, 12);
  if (m < 0) m += 12;
  double yy = m < 2 ? y - 1 : y;
  double era = floor(yy / 400);
  double yoe = yy - era * 400;
  double mp = fmod(m + 10, 12); /* March = 0 */
  double doy = floor((153 * mp + 2) / 5);
  double doe = yoe * 365 + floor(yoe / 4) - floor(yoe / 100) + doy;
  return era * 146097 + doe - 719468 + (d - 1);
}

static void civil_from_days(double z, double *y, int *m, int *d) {
  z += 719468;
  double era = floor(z / 146097);
  double doe = z - era * 146097;
  double yoe = floor((doe - floor(doe / 1460) + floor(doe / 36524) - floor(doe / 146096)) / 365);
  double doy = doe - (365 * yoe + floor(yoe / 4) - floor(yoe / 100));
  double mp = floor((5 * doy + 2) / 153);
  *d = (int)(doy - floor((153 * mp + 2) / 5) + 1);
  *m = (int)(mp < 10 ? mp + 2 : mp - 10);
  *y = yoe + era * 400 + (*m < 2 ? 1 : 0);
}

static double time_clip(double t) {
  if (!isfinite(t) || fabs(t) > 8.64e15) return NAN;
  return trunc(t) + 0.0;
}

static double make_time(double y, double mo, double d, double h, double mi, double s, double ms) {
  if (!isfinite(y) || !isfinite(mo) || !isfinite(d) || !isfinite(h) || !isfinite(mi) || !isfinite(s) || !isfinite(ms)) return NAN;
  double days = days_from_civil(trunc(y), trunc(mo), trunc(d));
  return days * MS_DAY + trunc(h) * 3600000.0 + trunc(mi) * 60000.0 + trunc(s) * 1000.0 + trunc(ms);
}

typedef struct { double y; int mo, d, h, mi, s, ms, wd; } dparts;

static void split_time(double t, dparts *p) {
  double days = floor(t / MS_DAY);
  double rem = t - days * MS_DAY;
  civil_from_days(days, &p->y, &p->mo, &p->d);
  p->h = (int)(rem / 3600000.0);
  p->mi = (int)(fmod(rem, 3600000.0) / 60000.0);
  p->s = (int)(fmod(rem, 60000.0) / 1000.0);
  p->ms = (int)fmod(rem, 1000.0);
  double wd = fmod(days + 4, 7);
  if (wd < 0) wd += 7;
  p->wd = (int)wd;
}

static const char *wdays[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
static const char *months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

/* ---- parsing ----
 * Date.parse takes the ISO format of the standard, and falls back to a
 * loose reading of everything else. What the loose reading accepts is not
 * in any standard; scripts rely on what browsers do. This one follows the
 * rules V8 documents for its parser, so that a string gives the same time
 * here as in Chrome and Node:
 *   - a word before the first number is ignored, text in parentheses too;
 *   - a number followed by ':' is part of the time, any other number is
 *     part of the date (up to three: month day year, or year month day
 *     when the first cannot be a day);
 *   - words: month names by their first three letters, am and pm, the
 *     zone names below; any other word after a number makes the text
 *     invalid;
 *   - + or - after a time or after UTC starts an offset (h, hh, hmm, hhmm,
 *     hh:mm).
 * Local time is UTC here, so a text without a zone is read as UTC. */

enum { DT_END, DT_NUM, DT_SYM, DT_WORD, DT_SPACE, DT_OTHER, DT_INVALID };
enum { KW_NONE, KW_MONTH, KW_AMPM, KW_ZONE, KW_T };
typedef struct { int type, n, len, kw, kwval; uint16_t sym; } dtok;
typedef struct { const uint16_t *s; uint32_t len, pos; dtok next; js_rt *rt; int stop; } dscan;   /* stop: the host stopped a long text */

#define D_NONE 0x7fffffff

static int d_space(uint16_t c) {
  return c == ' ' || (c >= 9 && c <= 13) || c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) ||
         c == 0x2028 || c == 0x2029 || c == 0x202f || c == 0x205f || c == 0x3000 || c == 0xfeff;
}

/* what ends a word: white space, but not the two Unicode line separators (V8 reads those as letters) */
static int d_wordbreak(uint16_t c) { return d_space(c) && c != 0x2028 && c != 0x2029; }

static const struct { char w[4]; int type, val; } d_words[] = {
  { "jan", KW_MONTH, 1 }, { "feb", KW_MONTH, 2 }, { "mar", KW_MONTH, 3 }, { "apr", KW_MONTH, 4 }, { "may", KW_MONTH, 5 },
  { "jun", KW_MONTH, 6 }, { "jul", KW_MONTH, 7 }, { "aug", KW_MONTH, 8 }, { "sep", KW_MONTH, 9 }, { "oct", KW_MONTH, 10 },
  { "nov", KW_MONTH, 11 }, { "dec", KW_MONTH, 12 }, { "am", KW_AMPM, 0 }, { "pm", KW_AMPM, 12 }, { "ut", KW_ZONE, 0 },
  { "utc", KW_ZONE, 0 }, { "z", KW_ZONE, 0 }, { "gmt", KW_ZONE, 0 }, { "cdt", KW_ZONE, -5 }, { "cst", KW_ZONE, -6 },
  { "edt", KW_ZONE, -4 }, { "est", KW_ZONE, -5 }, { "mdt", KW_ZONE, -6 }, { "mst", KW_ZONE, -7 }, { "pdt", KW_ZONE, -7 },
  { "pst", KW_ZONE, -8 }, { "t", KW_T, 0 },
};

static dtok d_scan(dscan *sc) {
  dtok t = { DT_END, 0, 0, KW_NONE, 0, 0 };
  if (sc->pos >= sc->len) return t;
  uint32_t start = sc->pos;
  uint16_t c = sc->s[sc->pos];
  if (c >= '0' && c <= '9') {
    /* leading zeros count for the length, and only nine digits for the value */
    int n = 0, sig = 0;
    while (sc->pos < sc->len && sc->s[sc->pos] == '0') sc->pos++;
    while (sc->pos < sc->len && sc->s[sc->pos] >= '0' && sc->s[sc->pos] <= '9') {
      if (sig < 9) n = n * 10 + (sc->s[sc->pos] - '0');
      sig++; sc->pos++;
    }
    t.type = DT_NUM; t.n = n; t.len = (int)(sc->pos - start);
    return t;
  }
  if (c == ':' || c == '-' || c == '+' || c == '.' || c == ')') { sc->pos++; t.type = DT_SYM; t.sym = c; return t; }
  if (c >= 'A' && !d_wordbreak(c)) {
    /* a word: letters and anything above them; its first three, in lower case, name it */
    uint32_t pre[3] = { 0, 0, 0 };
    int len = 0;
    while (sc->pos < sc->len && sc->s[sc->pos] >= 'A' && !d_wordbreak(sc->s[sc->pos])) {
      if (len < 3) pre[len] = sc->s[sc->pos] | 0x20;
      len++; sc->pos++;
    }
    t.type = DT_WORD; t.len = len;
    for (size_t i = 0; i < sizeof d_words / sizeof *d_words; i++) {
      const char *w = d_words[i].w;
      if (pre[0] == (uint32_t)w[0] && pre[1] == (uint32_t)w[1] && pre[2] == (uint32_t)w[2] && (len <= 3 || d_words[i].type == KW_MONTH)) {
        t.kw = d_words[i].type; t.kwval = d_words[i].val;
        break;
      }
    }
    return t;
  }
  if (d_space(c)) { sc->pos++; t.type = DT_SPACE; return t; }
  if (c == '(') {
    int balance = 0;
    do {
      if (POLL_CHARS(sc->rt, sc->pos - start)) { sc->stop = 1; sc->pos = sc->len; break; }
      if (sc->s[sc->pos] == ')') balance--;
      else if (sc->s[sc->pos] == '(') balance++;
      sc->pos++;
    } while (balance > 0 && sc->pos < sc->len);
    t.type = DT_OTHER;
    return t;
  }
  sc->pos++;
  t.type = DT_OTHER;
  return t;
}
static dtok d_next(dscan *sc) { dtok t = sc->next; sc->next = d_scan(sc); return t; }
static int d_skip(dscan *sc, uint16_t sym) {
  if (sc->next.type == DT_SYM && sc->next.sym == sym) { sc->next = d_scan(sc); return 1; }
  return 0;
}
static int d_fixed(const dtok *t, int len) { return t->type == DT_NUM && t->len == len; }
static int d_sign(const dtok *t) { return t->type == DT_SYM && (t->sym == '+' || t->sym == '-'); }
static int d_is_z(const dtok *t) { return t->type == DT_WORD && t->kw == KW_ZONE && t->len == 1; }

typedef struct {
  int day[3], nday, month, iso;         /* date numbers in the order read; a month given by name */
  int time[4], ntime, hour_offset;      /* hour, minute, second, millisecond; 0 or 12 for am and pm */
  int tz_sign, tz_hour, tz_min;
} dstate;

static int in_range(int x, int lo, int hi) { return x >= lo && x <= hi; }
static int day_add(dstate *d, int n) { if (d->nday >= 3) return 0; d->day[d->nday++] = n; return 1; }
static int time_add(dstate *d, int n) { if (d->ntime >= 4) return 0; d->time[d->ntime++] = n; return 1; }
static int time_add_final(dstate *d, int n) { if (!time_add(d, n)) return 0; while (d->ntime < 4) d->time[d->ntime++] = 0; return 1; }
static int time_expects(const dstate *d, int n) {
  return (d->ntime == 1 && in_range(n, 0, 59)) || (d->ntime == 2 && in_range(n, 0, 59)) || (d->ntime == 3 && in_range(n, 0, 999));
}
static void tz_set(dstate *d, int hours) { d->tz_sign = hours < 0 ? -1 : 1; d->tz_hour = hours * d->tz_sign; d->tz_min = 0; }
static int tz_expects(const dstate *d, int n) { return d->tz_hour != D_NONE && d->tz_min == D_NONE && in_range(n, 0, 59); }

/* the digits after the decimal point of the seconds, as milliseconds */
static int d_millis(const dtok *t) {
  int n = t->n, len = t->len;
  if (len == 1) return n * 100;
  if (len == 2) return n * 10;
  if (len > 3) {
    if (len > 9) len = 9;
    int f = 1;
    do { f *= 10; len--; } while (len > 3);
    n /= f;
  }
  return n;
}

/* The ISO format. Returns the first token it could not use (the loose
 * reading goes on from there, with what was read so far), DT_END when all
 * of the text was an ISO date, DT_INVALID when it started a time and broke
 * its rules. */
static dtok parse_iso(dscan *sc, dstate *d) {
  dtok bad = { DT_INVALID, 0, 0, KW_NONE, 0, 0 }, end = { DT_END, 0, 0, KW_NONE, 0, 0 };
  if (d_sign(&sc->next)) {
    dtok sign = d_next(sc);
    if (!d_fixed(&sc->next, 6)) return sign;
    int year = d_next(sc).n;
    if (sign.sym == '-' && year == 0) return sign;
    day_add(d, sign.sym == '-' ? -year : year);
  } else if (d_fixed(&sc->next, 4)) day_add(d, d_next(sc).n);
  else return d_next(sc);
  if (d_skip(sc, '-')) {
    if (!d_fixed(&sc->next, 2) || !in_range(sc->next.n, 1, 12)) return d_next(sc);
    day_add(d, d_next(sc).n);
    if (d_skip(sc, '-')) {
      if (!d_fixed(&sc->next, 2) || !in_range(sc->next.n, 1, 31)) return d_next(sc);
      day_add(d, d_next(sc).n);
    }
  }
  if (!(sc->next.type == DT_WORD && sc->next.kw == KW_T)) {
    if (sc->next.type != DT_END) return d_next(sc);
  } else {
    d_next(sc);
    if (!d_fixed(&sc->next, 2) || !in_range(sc->next.n, 0, 24)) return bad;
    int h24 = sc->next.n == 24;   /* 24:00:00.000 only */
    time_add(d, d_next(sc).n);
    if (!d_skip(sc, ':')) return bad;
    if (!d_fixed(&sc->next, 2) || !in_range(sc->next.n, 0, 59) || (h24 && sc->next.n > 0)) return bad;
    time_add(d, d_next(sc).n);
    if (d_skip(sc, ':')) {
      if (!d_fixed(&sc->next, 2) || !in_range(sc->next.n, 0, 59) || (h24 && sc->next.n > 0)) return bad;
      time_add(d, d_next(sc).n);
      if (d_skip(sc, '.')) {
        if (sc->next.type != DT_NUM || (h24 && sc->next.n > 0)) return bad;
        dtok ms = d_next(sc);
        time_add(d, d_millis(&ms));
      }
    }
    if (d_is_z(&sc->next)) { d_next(sc); tz_set(d, 0); }
    else if (d_sign(&sc->next)) {
      d->tz_sign = d_next(sc).sym == '+' ? 1 : -1;
      if (d_fixed(&sc->next, 4)) {
        int hm = d_next(sc).n;
        if (!in_range(hm / 100, 0, 23) || !in_range(hm % 100, 0, 59)) return bad;
        d->tz_hour = hm / 100; d->tz_min = hm % 100;
      } else {
        if (!d_fixed(&sc->next, 2) || !in_range(sc->next.n, 0, 23)) return bad;
        d->tz_hour = d_next(sc).n;
        if (!d_skip(sc, ':')) return bad;
        if (!d_fixed(&sc->next, 2) || !in_range(sc->next.n, 0, 59)) return bad;
        d->tz_min = d_next(sc).n;
      }
    }
    if (sc->next.type != DT_END) return bad;
  }
  /* a date alone is UTC; a date and time without a zone is local time (which is UTC here) */
  if (d->tz_hour == D_NONE && d->ntime == 0) tz_set(d, 0);
  d->iso = 1;
  return end;
}

static double parse_date2(js_rt *rt, dscan *scp);
/* *out is the time, or NaN; -1 when the host stopped the script on a long text */
static int parse_date(js_rt *rt, jstr *str, double *out) {
  str = str_flat(rt, str);
  dscan sc = { str->p, str->len, 0, { DT_END, 0, 0, KW_NONE, 0, 0 }, rt, 0 };
  *out = parse_date2(rt, &sc);
  return sc.stop ? -1 : 0;
}
static double parse_date2(js_rt *rt, dscan *scp) {
  dscan sc = *scp;
  double r = NAN;
  sc.next = d_scan(&sc);
  dstate d;
  memset(&d, 0, sizeof d);
  d.month = d.hour_offset = d.tz_sign = d.tz_hour = d.tz_min = D_NONE;
  dtok t = parse_iso(&sc, &d);
  if (t.type == DT_INVALID) goto done;
  int has_number = d.nday > 0;
  for (; t.type != DT_END; t = d_next(&sc)) {
    if (native_poll(rt) < 0) { sc.stop = 1; goto done; }
    if (t.type == DT_NUM) {
      has_number = 1;
      int n = t.n;
      if (d_skip(&sc, ':')) {
        if (d_skip(&sc, ':')) {   /* n:: */
          if (d.ntime) goto done;
          time_add(&d, n); time_add(&d, 0);
        } else {
          if (!time_add(&d, n)) goto done;
          if (sc.next.type == DT_SYM && sc.next.sym == '.') d_next(&sc);
        }
      } else if (d_skip(&sc, '.') && time_expects(&d, n)) {
        time_add(&d, n);
        if (sc.next.type != DT_NUM) goto done;
        dtok ms = d_next(&sc);
        time_add_final(&d, d_millis(&ms));
      } else if (tz_expects(&d, n)) {
        d.tz_min = n;
      } else if (time_expects(&d, n)) {
        time_add_final(&d, n);
        /* the time must end here: the end, a space, Z, + or - */
        if (sc.next.type != DT_END && sc.next.type != DT_SPACE && !d_is_z(&sc.next) && !d_sign(&sc.next)) goto done;
      } else {
        if (!day_add(&d, n)) goto done;
        d_skip(&sc, '-');
      }
    } else if (t.type == DT_WORD) {
      if (t.kw == KW_AMPM && d.ntime) d.hour_offset = t.kwval;
      else if (t.kw == KW_MONTH) { d.month = t.kwval; d_skip(&sc, '-'); }
      else if (t.kw == KW_ZONE && has_number) tz_set(&d, t.kwval);
      else {
        /* any other word: fine before the first number, if something stands between them */
        if (has_number) goto done;
        if (sc.next.type == DT_NUM) goto done;
      }
    } else if (d_sign(&t) && ((d.tz_hour == 0 && d.tz_min == 0) || d.ntime)) {
      /* an offset from UTC: after UTC, or after a time */
      d.tz_sign = t.sym == '-' ? -1 : 1;
      int n = 0, len = 0;
      if (sc.next.type == DT_NUM) { dtok nt = d_next(&sc); len = nt.len; n = nt.n; }
      has_number = 1;
      if (sc.next.type == DT_SYM && sc.next.sym == ':') { d.tz_hour = n; d.tz_min = D_NONE; }
      else if (len == 2 || len == 1) { d.tz_hour = n; d.tz_min = 0; }
      else if (len == 4 || len == 3) { d.tz_hour = n / 100; d.tz_min = n % 100; }
      else goto done;
    } else if ((d_sign(&t) || (t.type == DT_SYM && t.sym == ')')) && has_number) {
      goto done;
    }
  }
  /* the date */
  if (d.nday < 1) goto done;
  while (d.nday < 3) d.day[d.nday++] = 1;
  int year = 0, month, day;
  if (d.month == D_NONE) {
    if (d.iso || !in_range(d.day[0], 1, 31)) { year = d.day[0]; month = d.day[1]; day = d.day[2]; }
    else { month = d.day[0]; day = d.day[1]; year = d.day[2]; }
  } else {
    month = d.month;
    if (!in_range(d.day[0], 1, 31)) { year = d.day[0]; day = d.day[1]; }
    else { day = d.day[0]; year = d.day[1]; }
  }
  if (!d.iso) {
    if (in_range(year, 0, 49)) year += 2000;
    else if (in_range(year, 50, 99)) year += 1900;
  }
  if (!in_range(month, 1, 12) || !in_range(day, 1, 31)) goto done;
  /* the time */
  while (d.ntime < 4) d.time[d.ntime++] = 0;
  int h = d.time[0], mi = d.time[1], sec = d.time[2], ms = d.time[3];
  if (d.hour_offset != D_NONE) {
    if (!in_range(h, 0, 12)) goto done;
    h = h % 12 + d.hour_offset;
  }
  if (!in_range(h, 0, 23) || !in_range(mi, 0, 59) || !in_range(sec, 0, 59) || !in_range(ms, 0, 999)) {
    if (h != 24 || mi || sec || ms) goto done;
  }
  double tv = make_time(year, month - 1, day, h, mi, sec, ms);
  if (d.tz_sign != D_NONE) {
    double th = d.tz_hour == D_NONE ? 0 : d.tz_hour, tm = d.tz_min == D_NONE ? 0 : d.tz_min;
    double secs = th * 3600 + tm * 60;
    if (secs > 1073741823.0) goto done;
    tv -= d.tz_sign * secs * 1000.0;
  }
  r = time_clip(tv);
done:
  if (sc.stop) r = NAN;
  scp->stop = sc.stop;
  return r;
}

/* ---- methods ---- */

static int this_time(js_rt *rt, jsval t, double *out) {
  if (!V_ISOBJ(t) || O(t)->cls != JC_DATE) return THROW_TYPE("this is not a Date object.");
  *out = v_num(O(t)->u.prim.v);
  return 0;
}

NATIVE(date_ctor) {
  double t;
  if (rt->new_target == V_UNDEF) {
    t = date_now();
    dparts p; split_time(t, &p);
    char buf[96];
    snprintf(buf, sizeof buf, "%s %s %02d %04.0f %02d:%02d:%02d GMT+0000 (Coordinated Universal Time)", wdays[p.wd], months[p.mo], p.d, p.y, p.h, p.mi, p.s);
    *ret = V_STR(str_cstr(rt, buf));
    return 0;
  }
  jsval nt = rt->new_target;
  if (argc == 0) t = date_now();
  else if (argc == 1) {
    jsval v = argv[0];
    if (V_ISOBJ(v) && O(v)->cls == JC_DATE) t = v_num(O(v)->u.prim.v);
    else {
      jsval p;
      if (to_primitive(rt, v, 0, &p) < 0) return -1;
      if (V_ISSTR(p)) { if (parse_date(rt, S(p), &t) < 0) return -1; }
      else { if (to_number(rt, p, &t) < 0) return -1; t = time_clip(t); }
    }
  } else {
    double f[7] = { 0, 0, 1, 0, 0, 0, 0 };
    for (int i = 0; i < 7 && i < argc; i++) if (to_number(rt, argv[i], &f[i]) < 0) return -1;
    if (isfinite(f[0])) { double yi = trunc(f[0]); if (yi >= 0 && yi <= 99) f[0] = 1900 + yi; }
    t = time_clip(make_time(f[0], f[1], f[2], f[3], f[4], f[5], f[6]));
  }
  jobj *o = obj_create_from_ctor(rt, nt, rt->date_proto, JC_DATE);
  if (!o) return -1;
  o->u.prim.v = V_NUM(t);
  *ret = V_OBJ(o);
  return 0;
}

NATIVE(date_now_fn) { *ret = V_NUM(date_now()); return 0; }
NATIVE(date_parse) {
  jstr *s = to_string(rt, A(0));
  if (!s) return -1;
  double t;
  if (parse_date(rt, s, &t) < 0) return -1;
  *ret = V_NUM(t);
  return 0;
}
NATIVE(date_utc) {
  double f[7] = { NAN, 0, 1, 0, 0, 0, 0 };
  for (int i = 0; i < 7 && i < argc; i++) if (to_number(rt, argv[i], &f[i]) < 0) return -1;
  if (isfinite(f[0])) { double yi = trunc(f[0]); if (yi >= 0 && yi <= 99) f[0] = 1900 + yi; }
  *ret = V_NUM(time_clip(make_time(f[0], f[1], f[2], f[3], f[4], f[5], f[6])));
  return 0;
}

enum { G_TIME, G_YEAR, G_MONTH, G_DATE, G_DAY, G_HOURS, G_MINUTES, G_SECONDS, G_MS, G_TZ, G_YEAR2 };
NATIVE(date_get) {
  double t;
  if (this_time(rt, this_, &t) < 0) return -1;
  int which = (int)(intptr_t)data;
  if (t != t) { *ret = V_NUM(NAN); return 0; }
  dparts p; split_time(t, &p);
  double r;
  switch (which) {
  case G_TIME: r = t; break;
  case G_YEAR: r = p.y; break;
  case G_YEAR2: r = p.y - 1900; break;
  case G_MONTH: r = p.mo; break;
  case G_DATE: r = p.d; break;
  case G_DAY: r = p.wd; break;
  case G_HOURS: r = p.h; break;
  case G_MINUTES: r = p.mi; break;
  case G_SECONDS: r = p.s; break;
  case G_MS: r = p.ms; break;
  default: r = 0;
  }
  *ret = V_NUM(r);
  return 0;
}

/* setters: data is the first field (G_MS .. G_YEAR); arguments fill that field and the following smaller ones */
NATIVE(date_set) {
  double t;
  if (this_time(rt, this_, &t) < 0) return -1;
  int which = (int)(intptr_t)data;
  if (which == G_TIME) {
    double v;
    if (to_number(rt, A(0), &v) < 0) return -1;
    t = time_clip(v);
    O(this_)->u.prim.v = V_NUM(t);
    *ret = V_NUM(t);
    return 0;
  }
  double a[4];
  int n = argc < 4 ? argc : 4;
  for (int i = 0; i < n; i++) if (to_number(rt, argv[i], &a[i]) < 0) return -1;
  if (!n) { a[0] = NAN; n = 1; }
  if (t != t) { if (which != G_YEAR) { *ret = V_NUM(NAN); return 0; } t = 0; }
  dparts p; split_time(t, &p);
  double f[7] = { p.y, p.mo, p.d, p.h, p.mi, p.s, p.ms };
  int start;
  switch (which) {
  case G_YEAR: start = 0; if (n > 3) n = 3; break;
  case G_MONTH: start = 1; if (n > 2) n = 2; break;
  case G_DATE: start = 2; n = 1; break;
  case G_HOURS: start = 3; break;
  case G_MINUTES: start = 4; if (n > 3) n = 3; break;
  case G_SECONDS: start = 5; if (n > 2) n = 2; break;
  default: start = 6; n = 1;
  }
  for (int i = 0; i < n; i++) f[start + i] = a[i];
  t = time_clip(make_time(f[0], f[1], f[2], f[3], f[4], f[5], f[6]));
  O(this_)->u.prim.v = V_NUM(t);
  *ret = V_NUM(t);
  return 0;
}

static int fmt(js_rt *rt, jsval this_, int kind, jsval *ret) {
  double t;
  if (this_time(rt, this_, &t) < 0) return -1;
  char buf[128];
  if (t != t) {
    if (kind == 0) return THROW_RANGE("Invalid time value");
    *ret = V_STR(str_cstr(rt, "Invalid Date"));
    return 0;
  }
  dparts p; split_time(t, &p);
  char ys[16];
  if (p.y >= 0 && p.y <= 9999) snprintf(ys, sizeof ys, "%04.0f", p.y);
  else snprintf(ys, sizeof ys, "%c%06.0f", p.y < 0 ? '-' : '+', fabs(p.y));
  int hr12 = p.h % 12 == 0 ? 12 : p.h % 12;
  switch (kind) {
  case 0: snprintf(buf, sizeof buf, "%s-%02d-%02dT%02d:%02d:%02d.%03dZ", ys, p.mo + 1, p.d, p.h, p.mi, p.s, p.ms); break;
  case 1: snprintf(buf, sizeof buf, "%s %s %02d %04.0f %02d:%02d:%02d GMT+0000 (Coordinated Universal Time)", wdays[p.wd], months[p.mo], p.d, p.y, p.h, p.mi, p.s); break;
  case 2: snprintf(buf, sizeof buf, "%s %s %02d %04.0f", wdays[p.wd], months[p.mo], p.d, p.y); break;
  case 3: snprintf(buf, sizeof buf, "%02d:%02d:%02d GMT+0000 (Coordinated Universal Time)", p.h, p.mi, p.s); break;
  case 4: snprintf(buf, sizeof buf, "%s, %02d %s %04.0f %02d:%02d:%02d GMT", wdays[p.wd], p.d, months[p.mo], p.y, p.h, p.mi, p.s); break;
  case 5: snprintf(buf, sizeof buf, "%d/%d/%.0f", p.mo + 1, p.d, p.y); break;
  case 6: snprintf(buf, sizeof buf, "%d:%02d:%02d %s", hr12, p.mi, p.s, p.h < 12 ? "AM" : "PM"); break;
  default: snprintf(buf, sizeof buf, "%d/%d/%.0f, %d:%02d:%02d %s", p.mo + 1, p.d, p.y, hr12, p.mi, p.s, p.h < 12 ? "AM" : "PM"); break;
  }
  *ret = V_STR(str_cstr(rt, buf));
  return 0;
}
NATIVE(date_fmt) { return fmt(rt, this_, (int)(intptr_t)data, ret); }

/* for console output: the ISO text of a Date object, NULL when it is invalid. Runs no script code. */
jstr *date_iso_text(js_rt *rt, jobj *d) {
  jsval r;
  double t = v_num(d->u.prim.v);
  if (t != t || fmt(rt, V_OBJ(d), 0, &r) < 0) return NULL;
  return S(r);
}

NATIVE(date_to_json) {
  jsval tv;
  if (to_primitive(rt, this_, 1, &tv) < 0) return -1;
  if (V_ISNUM(tv) && !isfinite(v_num(tv))) { *ret = V_NULL; return 0; }
  return call_method(rt, this_, atom_cstr(rt, "toISOString"), 0, NULL, ret);
}

NATIVE(date_to_primitive) {
  if (!V_ISOBJ(this_)) return THROW_TYPE("Date.prototype[Symbol.toPrimitive] called on non-object");
  jstr *h = V_ISSTR(A(0)) ? S(A(0)) : NULL;
  if (!h) return THROW_TYPE("Invalid hint");
  int as_num = str_eq_ascii(rt, h, "number");
  if (!as_num && !str_eq_ascii(rt, h, "string") && !str_eq_ascii(rt, h, "default")) return THROW_TYPE("Invalid hint");
  jatom order[2] = { as_num ? rt->a_valueOf : rt->a_toString, as_num ? rt->a_toString : rt->a_valueOf };
  for (int i = 0; i < 2; i++) {
    jsval f, r;
    if (get_prop(rt, this_, order[i], &f) < 0) return -1;
    if (obj_is_callable(f)) {
      if (vm_call(rt, f, this_, 0, NULL, &r) < 0) return -1;
      if (!V_ISOBJ(r)) { *ret = r; return 0; }
    }
  }
  return THROW_TYPE("Cannot convert object to primitive value");
}

void init_date(js_rt *rt) {
  jobj *dp = obj_alloc(rt, JC_OBJECT, rt->object_proto);
  rt->date_proto = dp;
  jobj *c = ctor_new(rt, "Date", 7, date_ctor, dp);
  define_native(rt, c, "now", date_now_fn, 0);
  define_native(rt, c, "parse", date_parse, 1);
  define_native(rt, c, "UTC", date_utc, 7);
  static const struct { const char *n; int w; } getters[] = {
    { "getTime", G_TIME }, { "valueOf", G_TIME }, { "getFullYear", G_YEAR }, { "getUTCFullYear", G_YEAR }, { "getYear", G_YEAR2 },
    { "getMonth", G_MONTH }, { "getUTCMonth", G_MONTH }, { "getDate", G_DATE }, { "getUTCDate", G_DATE },
    { "getDay", G_DAY }, { "getUTCDay", G_DAY }, { "getHours", G_HOURS }, { "getUTCHours", G_HOURS },
    { "getMinutes", G_MINUTES }, { "getUTCMinutes", G_MINUTES }, { "getSeconds", G_SECONDS }, { "getUTCSeconds", G_SECONDS },
    { "getMilliseconds", G_MS }, { "getUTCMilliseconds", G_MS }, { "getTimezoneOffset", G_TZ },
  };
  for (size_t i = 0; i < sizeof getters / sizeof *getters; i++)
    obj_def(rt, dp, atom_cstr(rt, getters[i].n), V_OBJ(native_new(rt, getters[i].n, 0, date_get, (void *)(intptr_t)getters[i].w)), P_HIDDEN);
  static const struct { const char *n; int w, a; } setters[] = {
    { "setTime", G_TIME, 1 }, { "setFullYear", G_YEAR, 3 }, { "setUTCFullYear", G_YEAR, 3 }, { "setMonth", G_MONTH, 2 },
    { "setUTCMonth", G_MONTH, 2 }, { "setDate", G_DATE, 1 }, { "setUTCDate", G_DATE, 1 }, { "setHours", G_HOURS, 4 },
    { "setUTCHours", G_HOURS, 4 }, { "setMinutes", G_MINUTES, 3 }, { "setUTCMinutes", G_MINUTES, 3 },
    { "setSeconds", G_SECONDS, 2 }, { "setUTCSeconds", G_SECONDS, 2 }, { "setMilliseconds", G_MS, 1 }, { "setUTCMilliseconds", G_MS, 1 },
  };
  for (size_t i = 0; i < sizeof setters / sizeof *setters; i++)
    obj_def(rt, dp, atom_cstr(rt, setters[i].n), V_OBJ(native_new(rt, setters[i].n, setters[i].a, date_set, (void *)(intptr_t)setters[i].w)), P_HIDDEN);
  static const struct { const char *n; int k; } fmts[] = {
    { "toISOString", 0 }, { "toString", 1 }, { "toDateString", 2 }, { "toTimeString", 3 }, { "toUTCString", 4 }, { "toGMTString", 4 },
    { "toLocaleDateString", 5 }, { "toLocaleTimeString", 6 }, { "toLocaleString", 7 },
  };
  for (size_t i = 0; i < sizeof fmts / sizeof *fmts; i++)
    obj_def(rt, dp, atom_cstr(rt, fmts[i].n), V_OBJ(native_new(rt, fmts[i].n, 0, date_fmt, (void *)(intptr_t)fmts[i].k)), P_HIDDEN);
  define_native(rt, dp, "toJSON", date_to_json, 1);
  jobj *tp = native_new(rt, "[Symbol.toPrimitive]", 1, date_to_primitive, NULL);
  obj_def(rt, dp, &rt->s_toPrimitive->h, V_OBJ(tp), P_C);
  define_val(rt, rt->global, "Date", V_OBJ(c), P_HIDDEN);
}
