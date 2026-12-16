// SPDX-License-Identifier: GPL-2.0-or-later
/* The syntax tree shared by the parser (parse.c) and the code generator
 * (compile.c). Nodes live in an arena that is freed after compilation. */
#ifndef LIBJS_AST_H
#define LIBJS_AST_H
#include "jsi.h"

/* tokens: single characters are their own code; the rest start at 256 */
enum {
  T_EOF = 0, T_IDENT = 256, T_NUM, T_STR, T_TEMPLATE, T_PRIVATE, T_EQ2, T_EQ3, T_NE, T_NE2, T_LE, T_GE,
  T_LAND, T_LOR, T_NULLISH, T_OPTCHAIN, T_INC, T_DEC, T_SHL, T_SAR, T_SHR, T_EXP, T_ARROW, T_ELLIPSIS,
  T_ADD_EQ, T_SUB_EQ, T_MUL_EQ, T_DIV_EQ, T_MOD_EQ, T_EXP_EQ, T_SHL_EQ, T_SAR_EQ, T_SHR_EQ, T_AND_EQ,
  T_OR_EQ, T_XOR_EQ, T_LAND_EQ, T_LOR_EQ, T_NULL_EQ
};

enum {
  /* expressions */
  N_NUM = 1, N_STR, N_TEMPLATE, N_TAGGED, N_REGEXP, N_IDENT, N_THIS, N_SUPER, N_NEWTARGET,
  N_NULL, N_TRUE, N_FALSE, N_ARRAY, N_OBJECT, N_PROP, N_FUNC, N_CLASS, N_UNARY, N_UPDATE,
  N_BINARY, N_LOGICAL, N_ASSIGN, N_COND, N_CALL, N_NEW, N_MEMBER, N_INDEX, N_OPTCHAIN, N_SEQ,
  N_SPREAD, N_YIELD, N_AWAIT, N_HOLE, N_PAREN,
  /* patterns */
  N_ARRPAT, N_OBJPAT, N_DEFAULT, N_REST,
  /* statements */
  N_VAR, N_DECL, N_EXPR, N_BLOCK, N_IF, N_FOR, N_FORIN, N_FOROF, N_WHILE, N_DOWHILE,
  N_RETURN, N_BREAK, N_CONTINUE, N_THROW, N_TRY, N_SWITCH, N_CASE, N_LABEL, N_FUNCDECL,
  N_CLASSDECL, N_EMPTY, N_DEBUGGER
};

/* N_PROP kinds (node op) */
enum { PK_INIT, PK_GET, PK_SET, PK_METHOD, PK_SPREAD, PK_SHORTHAND, PK_FIELD, PK_PROTO };
/* node flags */
#define NF_COMPUTED 1   /* property key is an expression */
#define NF_OPTIONAL 2   /* ?. on this member or call */
#define NF_PREFIX 4     /* ++x */
#define NF_STATIC 8     /* class member */
#define NF_DELEGATE 16  /* yield* */
#define NF_COVERINIT 32 /* {a = 1} in an object literal: only valid as a pattern */
#define NF_AWAIT 64     /* for await */
#define NF_PAREN 128    /* the expression was parenthesized */
#define NF_TDZ 256      /* identifier reference needs a TDZ check */
#define NF_EVAL 512     /* a call of the form eval(...): a direct eval when eval is the built-in function */

/* declaration kinds */
enum { VK_VAR = 1, VK_LET, VK_CONST, VK_FUNC, VK_PARAM, VK_CLASS, VK_CATCH, VK_HIDDEN, VK_CLASSNAME };

/* scope kinds */
enum { SC_FUNC = 1, SC_BLOCK, SC_SCRIPT, SC_CATCH, SC_SWITCH, SC_CLASS, SC_FOR };

struct funcinfo;
struct scope;

typedef struct var {
  jatom name;
  uint8_t kind;
  uint8_t captured;  /* referenced from an inner function: lives in an env */
  uint8_t tdz;       /* needs a TDZ check on some reference */
  uint8_t inited;    /* resolve pass: the declaration was seen */
  int slot;          /* local slot, or env index when captured */
  int pos;           /* source offset of the declaration */
  struct var *next;
  struct scope *sc;
  struct node *fdecl; /* for VK_FUNC: the declaration to hoist */
  struct var *annexb; /* sloppy block function: the function-level var it also sets */
  struct var *evto;   /* a var of sloppy eval code that is the caller's variable: that variable */
  uint8_t evnew;      /* a var of sloppy eval code that the eval creates in the caller's var scope */
  uint8_t simple_catch; /* the parameter of catch (e): a var of the same name may be declared inside (Annex B) */
  jatom evname;       /* its name (the var may be hidden behind a catch parameter of the same name) */
} var;

typedef struct scope {
  struct scope *parent;
  struct funcinfo *fn;
  var *vars, *last;
  struct var **htab;  /* names to variables, once there are more than a few (scope_find) */
  uint32_t hmask, nvars;
  int kind;
  int nenv;          /* env slots */
  int has_env;
  int nlocal_base;
  struct var *evvar;  /* a function scope whose sloppy direct evals may add vars: the variable that holds them */
} scope;

typedef struct node node;

typedef struct funcinfo {
  node *params;      /* list of patterns */
  node *body;        /* statement list (or expression when FI_EXPRBODY) */
  jatom name;
  int flags;
  scope *sc;         /* parameters, var declarations and top-level lexical declarations */
  struct funcinfo *parent;
  int nparams, length;
  int simple_params;
  int uses_args, uses_this;
  var *argvar;
  int src_start, src_end;
  node *fields;      /* class constructors: instance field initializers (N_PROP list) */
  node *cls;         /* class constructors: the class node */
  int line;
  int strict;
  int has_eval;      /* a direct eval somewhere in it: nothing in sight of it may be left out of the environments */
} funcinfo;
#define FI_ARROW 1
#define FI_ASYNC 2
#define FI_GEN 4
#define FI_METHOD 8
#define FI_GETTER 16
#define FI_SETTER 32
#define FI_CTOR 64
#define FI_DERIVED 128
#define FI_EXPRBODY 256
#define FI_TOP 512
#define FI_FIELDINIT 1024
#define FI_DEFAULTCTOR 2048
#define FI_STATICINIT 4096
#define FI_EVAL 8192       /* the code of a direct eval */

struct node {
  uint8_t k;
  uint16_t op;
  uint16_t fl;
  int line, pos;
  node *a, *b, *c, *d;
  node *next;
  double num;
  jatom atom;        /* identifiers, string literals, property names */
  jstr *raw;         /* templates: raw text; regexps: flags */
  funcinfo *fn;
  scope *sc;
  var *v;            /* identifiers: resolved binding (NULL = global) */
};

typedef struct arena { struct arena *next; size_t used, cap; char data[]; } arena;

typedef struct parser {
  js_rt *rt;
  const char *src; size_t len;
  size_t pos;               /* lexer position */
  int line;
  /* current token */
  int tok; size_t tstart, tend; int tline; int nl_before;
  double tnum; jatom tatom; jstr *traw; int tesc; /* identifier or string had escapes */
  int ttail;                /* template: this chunk ends the template */
  /* previous token end, for ASI and source ranges */
  size_t prev_end; int prev_line;
  arena *ar;
  funcinfo *fn;
  scope *sc;
  int in_func, in_gen, in_async, in_class_field;
  int depth;
  int walk;                 /* depth of the resolver or the code generator in the tree */
  char *err; size_t errsz; int errline; int failed;
  const char *file;
  jstr *srcstr;
  int any_ev;               /* some scope has an evvar: names that leave such a scope are looked up there first */
} parser;

/* Recursion limits. The parser, the resolver and the code generator recurse
 * in C, and a UC.OS program has a 1 MiB stack. MAX_DEPTH bounds the parser
 * (each nested construct counts two or three). MAX_WALK bounds the two tree
 * walkers: a tree can be far deeper than the parser ever recursed, because
 * a.b.c... and f()()... are built by loops. (a + b + c + ... is too, but
 * both walkers go down such a chain in a loop, so its length is free.) */
#define MAX_DEPTH 300
#define MAX_WALK 1500

void *pmalloc(parser *p, size_t n);
node *parse_script(parser *p);
node *parse_eval(parser *p, scope *outer, int strict);
var *scope_find(scope *s, jatom name);
void scope_link(parser *p, scope *s, var *v, int at_head);

#endif
