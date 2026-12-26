/**
 * The scanner is an extension to the built-in lexer that handles cases that are hard or impossible to express with the
 * high-level grammar rules.
 * Since Haskell is indentation sensitive and uses parse errors to end layouts, this component has many
 * responsibilities.
 *
 * tree-sitter runs the scanner at every position repeatedly until it fails, after which the built-in lexer consumes one
 * token.
 * When the scanner succeeds, it returns the index of a symbol in the `externals` array in `grammar/externals.js`, which
 * is then processed like other grammar symbols, except that it terminates any conflict branches in which the symbol
 * isn't valid.
 * The scanner's state is persisted and passed into the next run, but it is discarded when the scanner fails, i.e. when
 * it yields control back to the built-in lexer.
 *
 * The high-level workflow of the scanner consists of three distinct modes.
 * When the first character after whitespace is a newline, the scanner starts newline lookahead, otherwise it processes
 * an interior position.
 * If the state indicates that the previous run performed newline lookahead, it enters newline processing mode.
 *
 * In interior mode, a single lexing pass is performed.
 *
 * Such a pass consists of two steps:
 *
 * In the first step, the scanner identifies the immediate token by branching on the first character after whitespace
 * and examining different conditions to select one of the variants of the enum `Lexed`, which enumerates all known,
 * interesting, situations.
 * The position of the lexer may be advanced in the process to look at subsequent characters.
 * To avoid having to arrange different parts of the logic according to how many characters have been consumed,
 * lookahead is written to an array in the transient state on demand, so that each component can specify the index
 * relative to the position at the beginning of the run (modulo whitespace).
 * The entry point for this step is the function `lex`.
 *
 * The second step is different for each mode.
 * In interior mode, the `Lexed` token determines which symbol to return to the grammar based on the current state, like
 * layout contexts and valid symbols.
 * Most symbols do not contain any text, but only act as conditions in the grammar, but for symbolic operators, CPP,
 * comments, pragmas, and quasiquotes, the lexer is advanced to the end of the token and `mark_end` is called to
 * communicate the range to tree-sitter.
 *
 * In newline lookahead mode, the scanner performs repeated lexing passes until it encounters a `Lexed` token that is
 * not CPP or a comment.
 * In the second step of each pass, the token determines whether to terminate and/or which flags to set in the state to
 * guide processing in the next run.
 * If the lookahead loop has only made a single lexing pass that did not consume any characters of the following token
 * (because the first character did not match any of the conditions for lexing that require more lookahead), the scanner
 * switches to newline processing mode directly; otherwise it terminates the run after storing the newline information
 * in the persistent state.
 * This is possible by succeeding with the symbol `UPDATE`, which is mapped to `_update` in `externals`.
 * tree-sitter does not create a node in the parse tree for this symbol if `mark_end` wasn't called after consuming
 * lookahead, and immediately calls the scanner again at the same position.
 *
 * Before a token that cannot end a layout and is no comment, which most lines start with, a single run handles the newline
 * instead, see `newline_first`.
 *
 * In all other cases, the scanner ends up in newline processing mode, in which it performs a series of highly
 * order-sensitive steps based on the data collected in lookahead mode, potentially returning multiple symbols in
 * successive runs until none of the newline-related conditions match.
 * This procedure ensures that nested layouts are terminated at the earliest position instead of extending over all
 * subsequent (top-level) whitespace, comments and CPP up to the next layout element.
 * Only when all layouts are terminated will the scanner process the final `Lexed` token that it stored in the state in
 * lookahead mode, using the same logic as in interior mode, and update the state to disable newline processing for the
 * next run.
 */

#include "tree_sitter/alloc.h"
#include "tree_sitter/array.h"
#include "tree_sitter/parser.h"

#include "unicode.h"
#include <assert.h>
#include <stdbool.h>

#define PEEK env->lexer->lookahead

#ifdef TREE_SITTER_DEBUG

#include <locale.h>

#define S_ADVANCE advance(env)
#define S_SKIP env->lexer->advance(env->lexer, true)
#define MARK(s) mark_debug(env, s)
#define dbg(...) do { fprintf(stderr, __VA_ARGS__); } while (0)

#else

// Move the parser position one character to the right.
#define S_ADVANCE advance(env)

// Move the parser position one character to the right, treating the consumed character as whitespace.
#define S_SKIP env->lexer->advance(env->lexer, true)

/**
 * Instruct the lexer that the current position is the end of the potentially detected symbol, causing the next run to
 * be started after this character in the success case.
 *
 * This is useful if the validity of the detected symbol depends on what follows.
 */
#define MARK(s) env->lexer->mark_end(env->lexer)

#define dbg(...) do {} while (0)

#endif

// Short circuit a parse step: If the argument expression returns 0, continue; otherwise return its result.
// This is used with enums, so casting to unsigned should not cause problems.
#define SEQ(expr) do { unsigned res = (unsigned) expr; if (res) return res; } while (0)

// --------------------------------------------------------------------------------------------------------
// Symbols
// --------------------------------------------------------------------------------------------------------

/**
 * These indices match the external arrays in `grammar/externals.js` and `hsc/grammar.js`.
 * tree-sitter passes an array of booleans to the scanner whose entries are `true` if the symbol at the corresponding
 * index is valid at the current parser position.
 */
typedef enum {
  FAIL,
  SEMICOLON,
  START,
  START_DO,
  START_CASE,
  START_IF,
  START_LET,
  START_QUOTE,
  START_GADT,
  START_EXPLICIT,
  END,
  END_EXPLICIT,
  START_BRACE,
  END_BRACE,
  START_TEXP,
  START_BRACKET,
  START_GUARD,
  START_CONDITION,
  END_TEXP,
  START_BODY,
  ELSE,
  OF,
  IN,
  ARROW,
  COMMENT,
  HADDOCK,
  CPP,
  PRAGMA,
  QQ_START,
  QQ_BODY,
  SPLICE,
  QUAL_DOT,
  TIGHT_DOT,
  PREFIX_DOT,
  DOTDOT,
  TIGHT_AT,
  PREFIX_AT,
  TIGHT_BANG,
  PREFIX_BANG,
  TIGHT_TILDE,
  PREFIX_TILDE,
  PREFIX_PERCENT,
  QUALIFIED_OP,
  LEFT_SECTION_OP,
  SECTION_VARSYM,
  SECTION_CONSYM,
  CLOSING_STAR,
  MINUS,
  CONTEXT,
  DATA_INFIX,
  TYPE_INSTANCE,
  VARSYM,
  CONSYM,
  UNBOXED_START,
  UNBOXED_END,
  SIZED_INTEGER,
  PROC,
  REC,
  PATTERN,
  NAME,
#ifdef HSC_EXT
  HSC_START_BRACE,
  HSC_HASH,
  HSC_ARGS_NESTED,
  HSC_ARGS_NEWLINE,
#endif
  UPDATE,
  // Not an external: the result of an unterminated block comment, see `block_comment`.
  UNTERMINATED_COMMENT,
} Symbol;

#ifdef TREE_SITTER_DEBUG

static const char *sym_names[] = {
  "fail",
  "semicolon",
  "start",
  "start_do",
  "start_case",
  "start_if",
  "start_let",
  "start_quote",
  "start_gadt",
  "start_explicit",
  "end",
  "end_explicit",
  "start_brace",
  "end_brace",
  "start_texp",
  "start_bracket",
  "start_guard",
  "start_condition",
  "end_texp",
  "start_body",
  "else",
  "of",
  "in",
  "arrow",
  "comment",
  "haddock",
  "cpp",
  "pragma",
  "qq_start",
  "qq_body",
  "splice",
  "tight_dot",
  "proj_dot",
  "prefix_dot",
  "dotdot",
  "tight_at",
  "prefix_at",
  "tight_bang",
  "prefix_bang",
  "tight_tilde",
  "prefix_tilde",
  "prefix_percent",
  "qualified_op",
  "left_section_op",
  "section_varsym",
  "section_consym",
  "closing_star",
  "minus",
  "context",
  "data_infix",
  "type_instance",
  "varsym",
  "consym",
  "unboxed_start",
  "unboxed_end",
  "sized_integer",
  "proc",
  "rec",
  "pattern",
  "name",
#ifdef HSC_EXT
  "hsc_start_brace",
  "hsc_hash",
  "hsc_args_nested",
  "hsc_args_newline",
#endif
  "update",
  "unterminated_comment",
};

#endif

// --------------------------------------------------------------------------------------------------------
// Data
// --------------------------------------------------------------------------------------------------------

#ifdef TREE_SITTER_DEBUG

typedef struct {
  int marked;
  const char *marked_by;
} Debug;

#endif

/**
 * Different sorts of layout contexts that require special treatment.
 */
typedef enum {
  DeclLayout,
  DoLayout,
  CaseLayout,
  LetLayout,
  QuoteLayout,
  GadtLayout,
  MultiWayIfLayout,
  Braces,
  Record,
  TExp,
  Bracket,
  Unboxed,
  Guard,
#ifdef HSC_EXT
  HscBraces,
#endif
  ModuleHeader,
  NoContext,
} ContextSort;

#ifdef TREE_SITTER_DEBUG

static char const *context_names[] = {
  "decls",
  "do",
  "case",
  "let",
  "quote",
  "gadt",
  "multi_way_if",
  "braces",
  "record",
  "texp",
  "bracket",
  "unboxed",
  "guard",
#ifdef HSC_EXT
  "hsc-braces",
#endif
  "module_header",
  "none",
};

#endif

/**
 * What the current alternative or declaration of a layout already contains, which decides whether a following `|` or
 * `where` continues it or ends the layout.
 */
typedef enum {
  GuardClause = 1,
  WhereClause = 2,
  // The `=` or arrow after the head.
  BodyClause = 4,
  // A lambda whose arrow comes next, and one whose arrow is the current token, see `arrow_in_guard`.
  LambdaHead = 8,
  LambdaArrow = 16,
  // A type annotation, whose arrows belong to the type, see `arrow_in_guard`.
  Annotation = 32,
} Clause;

/**
 * Each context record represents `count` identical contexts. A `NoContext` record instead repeats the preceding
 * `pattern_width` raw records for `extra_cycles` additional copies; that pattern may itself contain repeat records.
 * Markers are not layout contexts: stack readers must skip them or expand their final cycle before removing a context.
 */
typedef struct {
  ContextSort sort;
  // The `Clause` flags of the current item of a layout.
  uint32_t clauses;
  uint32_t indent;
  uint32_t count;
  uint32_t pattern_width;
  uint32_t extra_cycles;
} Context;

/**
 * This enumerates the lookahead tokens that have special meaning in the scanner.
 */
typedef enum {
  LNothing,
  LEof,
  LWhere,
  LIn,
  LThen,
  LElse,
  LOf,
  LDeriving,
  LModule,
  LUpper,
  LQualifiedOp,
  LAnnotation,
  LTick,
  LSymop,
  LSymopSpecial,
  LDotDot,
  LDotId,
  LDotSymop,
  LDotOpen,
  LDollar,
  LBang,
  LTilde,
  LAt,
  LPercent,
  LHash,
  LLabel,
  LBar,
  LArrow,
  LLArrow,
  LCArrow,
  LTexpCloser,
  LEquals,
  LQuoteClose,
  LPragma,
  LBlockComment,
  LLineComment,
  LBraceClose,
  LBraceOpen,
  LBracketOpen,
  LUnboxedClose,
  LSemi,
  LCppElse,
  LCpp,
#ifdef HSC_EXT
  LHscHash,
#endif
} Lexed;

#ifdef TREE_SITTER_DEBUG

static const char *token_names[] = {
  "nothing",
  "eof",
  "where",
  "in",
  "then",
  "else",
  "of",
  "deriving",
  "module",
  "upper",
  "qualified-op",
  "annotation",
  "tick",
  "symop",
  "symop-special",
  "dot-dot",
  "dot-id",
  "dot-symop",
  "dot-open",
  "dollar",
  "bang",
  "tilde",
  "at",
  "percent",
  "hash",
  "label",
  "bar",
  "arrow",
  "linear-arrow",
  "ctr",
  "texp-closer",
  "equals",
  "quote-close",
  "pragma",
  "block-comment",
  "block-comment-close",
  "line-comment",
  "brace-close",
  "brace-open",
  "bracket-open",
  "unboxed-close",
  "semi",
  "cpp-else",
  "cpp",
#ifdef HSC_EXT
  "hsc-hash",
#endif
};

#endif

/**
 * The current newline mode.
 * `NInit` is set during newline lookahead, and `NProcess` when lookahead has finished.
 * After processing is complete, the state is reset to `NInactive`.
 * `NResume` is a special variant that forces newline lookahead mode when a run starts without requiring a newline.
 * This is used for the beginning of the file and after pragmas (see `pragma`).
 */
typedef enum {
  NInactive,
  NInit,
  NProcess,
  NResume,
} NewlineState;

/**
 * The two newline modes need to operate across multiple scanner runs and adapt their behavior to the context
 * established by previous runs, encoded by this persistent state.
 */
typedef struct {
  NewlineState state;
  // The final token encountered after skipping comments and CPP.
  Lexed end;
  // The indent of `end`, used to decide layout actions before parsing intermediate extras.
  uint32_t indent;
  // When there is no token after extras, we shouldn't start layouts.
  bool eof;
  // Prohibit layout semicolons in future runs.
  bool no_semi;
  // Prohibit layout semicolons in future runs, but can be relaxed by some actions.
  // See `explicit_semicolon`.
  bool skip_semi;
  // Lookahead has advanced into `end`, so the scanner has to be restarted before processing the newline result.
  bool unsafe;
} Newline;

/**
 * The vector for the layout context stack.
 */
typedef Array(Context) Contexts;

/**
 * Whenever the lexer is advanced over non-(leading-)whitespace, the consumed character is appended to this vector.
 * This avoids having to ensure that different components that need to examine multiple lookahead characters have to be
 * run in the correct order.
 * Instead, we refer to lookahead by the character's index using the interface described in the section 'Lookahead'.
 *
 * For example, the functions `peek0`, `char0`, `char1` operate on the first/second character relative to the start of
 * the scanner run, and the implementation advances the lexer position when it is necessary.
 *
 * The field `offset` can be used to reset relative indexing to the current lexer position.
 * This is used, for example, in `newline_lookahead`, to perform repeated lexing passes, since `lex` uses the lookahead
 * interface.
 * After processing a `Lexed` token, `newline_lookahead` continues seeking ahead after comments and CPP, and when it
 * encounters the next token, it calls `reset_lookahead` to set `offset` to the current position, ensuring that `lex`
 * can use `char0` to test the following character.
 *
 * The terminology for advancing is:
 * - "Advance before character C at index N" means "`lexer->lookahead` returns C, but 'Lookahead' does not contain C and
 *   has size N"
 * - "Advance over character C at index N" means "`lexer->lookahead` returns the character following C, 'Lookahead'
 *   contains C and has size N+1" (or "advance before N+1")
 * - If the size of 'Lookahead' is already larger than N, and therefore C can be read from the vector, the
 *   postconditions may not hold (when independent steps access lookahead at different indexes)
 *
 * Example:
 *
 * Assume we are parsing the following line, and the scanner is called right after the `a` in the right-hand side:
 *
 * > calc a b = a Library.Math.** b
 *               ^ (lexer position: before the character above the ^, `lexer->lookahead` returns the space)
 * || 0/0 (content of `data` between bars, empty; `len` after bars, `offset` after slash)
 *
 * 'Lookahead' is initialized with `len = 0` and `offset = 0`.
 *
 * The full lookahead string (stored in tree-sitter's internals) at this position is ` Library.Math.** b`, and all
 * _absolute_ indexes point into that string.
 * Since tree-sitter only exposes the "next" character at a time, indexing requires advancing the lexer and copying
 * characters to 'Lookahead' on demand.
 *
 * An initial `skip_space` advances over the space between `a` and `Lib`, which does not update 'Lookahead'.
 *
 * > calc a b = a Library.Math.** b
 *                ^
 * || 0/0
 *
 * The uppercase character in `Lib` triggers the detection of qualified operators in `qualified_op`, which repeatedly
 * lexes module segments and dots.
 *
 * The module segment step starts (in `conid`) by checking that the next character is upper case using `peek0` (short
 * for `peek(0)`), which accesses the _first_ lookahead character – but _first_ is always relative to the current
 * `offset`.
 * We call the relative index `rel` and the absolute one `abs = offset + rel`.
 * Before `Lib`, this translates to `abs = rel = 0`.
 *
 * `peek` checks if 'Lookahead' already contains the character for this index (`abs < len`), so it can directly return
 * the value at `data[abs]`, which fails, since the vector is empty.
 * Instead, it will fetch the character directly from the tree-sitter lexer.
 * The lexer provides one character of lookahead outside of 'Lookahead', which is enough for this case.
 * `peek` is a conservative action, so it will not copy the character to 'Lookahead', and leave the lexer position
 * unchanged.
 *
 * `L` is upper case, so `qualified_op` switches to the next phase: Advancing to the end of the module segment, which
 * amounts to advancing before the first character that is not an identifier character:
 *
 * > advance_while(1, is_inner_id_char)
 *
 * This function applies the specified predicate to the character at the specified index.
 * If that returns `true`, it advances over the character and increments the index.
 * These steps are repeated until the predicate is `false`.
 * The index is returned, pointing to the character after the module segment.
 *
 * `peek0` doesn't modify lookahead, so the next character is still `L`.
 * We don't need to validate it again, so the starting index specified to `advance_while` is `1`.
 *
 * Let's look at the steps performed by this function in detail.
 * It starts by accessing the character at the initial index, calling `peek(1)`.
 * As for the `L` check, this calculates `abs = offset + rel = 0 + 1` and determines that it is smaller than `len`,
 * again.
 * However, this time the requested character is the _second_ lookahead character, so `peek` calls `advance_before(1)`,
 * which calls `advance` as many times as needed to access the character via `lexer->lookahead`, which is
 * `offset + n - len` times, so _once_ in this case.
 * The result is that `L` is copied to 'Lookahead' and `lexer->advance` is invoked one time, resulting in this new
 * state:
 *
 * > calc a b = a Library.Math.** b
 *                 ^
 * || 1/0
 *
 * Now `lexer->lookahead` returns `i`, which `conid` successfully validates as an "inner ID character", so it increments
 * the index to 2.
 * `peek(2)` performs the exact same steps as `peek(1)`, as do all subsequent steps until `peek(7)` returns `.`, which
 * fails the predicate, terminating the loop without advancing and returning 7 from `conid`, with the final state:
 *
 * > calc a b = a Library.Math.** b
 *                       ^
 * || 7/0
 *
 * `qualified_op` now examines the returned index:
 * If it is 0, the first character was not upper case and there is no module segment at this position, so lexing fails
 * and the scanner returns control to tree-sitter.
 * Otherwise, it calls `char_at(7, '.')` to require that the character after the module segment is a dot, with the same
 * consequences.
 *
 * Since our test code meets these conditions, `qualified_op` continues with `reset_lookahead_to(8)`.
 * This sets `offset` to 8, causing all future lookahead actions that use relative indexes to operate on characters
 * _after_ this new offset.
 * Here this is the first character after the dot, `M`.
 * Note that modifying the offset does not advance the lexer right away, so the lexer position will remain at 7:
 *
 * > calc a b = a Library.Math.** b
 *                       ^ (zero-based index 7)
 * || 7/8
 *
 * After a dot, `qualified_op` decides what to do next by determining whether what follows is a symbolic operator by
 * calling `symop_lookahead`, which uses the same predicate-based function as before, `advance_while(0, symop_char)`.
 * When that function calls `peek(0)`, the absolute index `offset + 0 = 8` is requested, which is not available, so the
 * lexer is advanced once:
 *
 * > calc a b = a Library.Math.** b
 *                        ^
 * || 8/8
 *
 * Note that `len == 8` means there are eight characters in 'Lookahead', up to and including the dot, while the index
 * `offset == 8` refers to the _ninth_ character, `M`.
 *
 * `M` is not a symop character, so `qualified_op` restarts the loop and parses the next module segment.
 * The process is identical to the previous iteration except for the value of `offset`, which causes all steps that
 * examine relative lookahead with `peek0` and `peek_at` add 8 to each index.
 *
 * Once the second dot is parsed, the symop test will succeed after advancing over both asterisks, which satisfies the
 * termination condition in `qualified_op`, and the scanner run finishes with the final state:
 *
 * > calc a b = a Library.Math.** b
 *                               ^
 * || 15/13
 */
typedef struct {
  int32_t *contents;
  uint32_t size;
  uint32_t capacity;
  uint32_t offset;
} Lookahead;

/**
 * A token that a run recognized, but whose end the lookahead had already passed, so the next run has to lex it.
 */
typedef enum {
  NoPending,
  // A name that starts with an uppercase letter beyond ASCII, which the lexer does not tell from a variable.
  PendingName,
  // The operator `$` or `$$` before a keyword.
  PendingDollar,
} Pending;

typedef struct {
  bool initialized;
  Pending pending;
  // The next bar starts the body of a quasiquote, which can start with an operator character, as in `[q|#x|]`.
  bool quoter;
  Contexts contexts;
  Newline newline;
  Lookahead lookahead;
} State;

/**
 * Transient state and stuff provided by tree-sitter.
 */
typedef struct {
  TSLexer *lexer;
  const bool *symbols;
  uint32_t symop;
  uint32_t lookahead_column;
  bool comment_closed;
  State *state;
#ifdef TREE_SITTER_DEBUG
  Debug debug;
#endif
} Env;

static Env env_new(TSLexer *l, const bool * symbols, State *state) {
  return (Env) {
    .lexer = l,
    .symbols = symbols,
    .symop = 0,
    .state = state,
#ifdef TREE_SITTER_DEBUG
    .debug = {.marked = -1, .marked_by = ""},
#endif
  };
}

static void reset_newline(Env *env) { env->state->newline = (Newline) {0}; }

static bool newline_active(Env *env) { return env->state->newline.state == NInit || env->state->newline.state == NProcess; }

static bool newline_init(Env *env) { return env->state->newline.state == NInit; }

// --------------------------------------------------------------------------------------------------------
// Lexer interaction
// --------------------------------------------------------------------------------------------------------

static inline bool lexer_eof(TSLexer *lexer) { return lexer->lookahead == 0 && lexer->eof(lexer); }

static inline bool is_eof(Env *env) { return lexer_eof(env->lexer); }

static inline bool not_eof(Env *env) { return !is_eof(env); }

#ifdef TREE_SITTER_DEBUG
static uint32_t column(Env *env) {
  return is_eof(env) ? 0 : env->lexer->get_column(env->lexer);
}
#endif

static Symbol valid_layout_start_sym(Env *env);

/**
 * tree-sitter's lexer interface maintains a current position that determines the lookahead character and the range of
 * text that is associated with the symbol selected by the scanner, if `mark_end` is called.
 *
 * It's not possible to read earlier characters once the lexer has advanced over them, so this function appends the
 * lookahead character to the array `lookahead` in the `State`.
 *
 * Don't add zeroes to the lookahead buffer when hitting EOF – it causes `no_lookahead` to report false negatives.
 */
static void advance(Env *env) {
  if (not_eof(env)) {
    if (env->state->lookahead.size == 0 && valid_layout_start_sym(env) != FAIL)
      env->lookahead_column = env->lexer->get_display_column(env->lexer, 8);
    array_push(&env->state->lookahead, PEEK);
    env->lexer->advance(env->lexer, false);
  }
}

static bool set_result_symbol(Env *env, Symbol result) {
  if (result != FAIL) {
    env->lexer->result_symbol = (TSSymbol) result;
    return true;
  }
  return false;
}

#ifdef TREE_SITTER_DEBUG

static void mark_debug(Env *env, const char *restrict marked_by) {
  dbg("mark: %s\n", marked_by);
  env->debug.marked = (int) column(env);
  env->debug.marked_by = marked_by;
  env->lexer->mark_end(env->lexer);
}

#endif

/**
 * `inline` has a noticeable impact, reaching parity with a macro.
 */
static inline bool valid(Env *env, Symbol s) { return env->symbols[s]; }

// --------------------------------------------------------------------------------------------------------
// Symbol constructors
// --------------------------------------------------------------------------------------------------------

static Symbol finish(Symbol s, const char *restrict desc) {
  // Suppress unused param warning
  (void) desc;
  dbg("finish: %s\n", desc);
  return s;
}

static Symbol finish_if_valid(Env *env, Symbol s, const char *restrict desc) {
  if (valid(env, s)) return finish(s, desc);
  return FAIL;
}

static Symbol finish_marked(Env *env, Symbol s, const char *restrict desc) {
  (void) desc;
  MARK(desc);
  return s;
}

static Symbol update_state(const char *restrict desc) {
  return finish(UPDATE, desc);
}

// --------------------------------------------------------------------------------------------------------
// Lookahead
// --------------------------------------------------------------------------------------------------------

/**
 * Ensure that at least `abs + 1` characters are present in the lookahead buffer by calling `advance` `len - abs + 1`
 * times.
 */
static void advance_over_abs(Env *env, uint32_t abs) {
  for (uint32_t i = env->state->lookahead.size; i <= abs; i++) S_ADVANCE;
}

/**
 * Ensure that at least `rel` characters after and including the current `offset` are present in the lookahead buffer by
 * calling `advance` as often as the difference between the desired index (`offset + rel`) and one less than the current
 * buffer size.
 *
 * Note: The character at the offset is included in the range, so that when `len == offset == rel == 0`, this function
 * advances once, over the character at index 0.
 */
static void advance_over(Env *env, uint32_t rel) {
  advance_over_abs(env, env->state->lookahead.offset + rel);
}

/**
 * Skip whitespace relative to `offset`, but keep characters that have already been copied to the buffer.
 *
 * Example:
 *
 * > a = b
 *    ^
 *
 * Assume step A sets `offset` to 1, pointing to the first space.
 * Step B calls `peek1`, to look at the `=`. This needs to advance over the space, which is copied to the lookahead
 * buffer, causing `lexer->lookahead` to return `=`.
 * Step C then calls `peek0`, sees that it is a space, and requests that it be skipped. Since it is already in the
 * buffer, calling `lexer-advance` would skip the wrong character.
 *
 * Hence, this function only skips indexes larger than the lookahead buffer's `len`.
 *
 * Additionally, if `offset` has been set to a position outside of the buffer, all characters up to that index are
 * copied to the buffer beforehand.
 */
static void skip_over(Env *env, uint32_t rel) {
  Lookahead *l = &env->state->lookahead;
  // Subtraction is safe because the condition establishes that `offset` is at least 1
  if (l->offset > l->size) advance_over_abs(env, l->offset - 1);
  uint32_t abs = l->offset + rel;
  for (uint32_t i = env->state->lookahead.size; i <= abs; i++) S_SKIP;
}

/**
 * Ensure that the lookahead buffer is large enough to allow reading the `n`th character.
 * Since `lexer->lookahead` points at the character after the buffer, it must have `offset + n - 1` elements.
 */
static void advance_before(Env *env, uint32_t rel) {
  uint32_t abs = env->state->lookahead.offset + rel;
  if (abs > 0) advance_over_abs(env, abs - 1);
}

/**
 * Return the lookahead character with index `n`.
 * If the index is larger than the lookahead buffer, return 0.
 *
 * Unsafe insofar as that it does not advance if the index points outside of the lookahead buffer.
 * This may happen in regular operation when a tool like `seq` attempts to look beyond EOF.
 */
static int32_t unsafe_peek_abs(Env *env, uint32_t abs) {
  return
    abs < env->state->lookahead.size ?
    env->state->lookahead.contents[abs] :
    0;
}

/**
 * Return the lookahead character with index `offset + n`.
 * See `unsafe_peek_abs`.
 */
static int32_t unsafe_peek(Env *env, uint32_t rel) {
  return unsafe_peek_abs(env, env->state->lookahead.offset + rel);
}

#ifdef TREE_SITTER_DEBUG

static void debug_peek(Env *env, uint32_t rel) {
  uint32_t abs = env->state->lookahead.offset + rel;
  dbg("peek ");
  if (env->state->lookahead.offset > 0) dbg("%u->", env->state->lookahead.offset);
  dbg("%u", rel);
  if (abs < env->state->lookahead.size)
    dbg(" cached | len: %u", env->state->lookahead.size);
  else if (abs > env->state->lookahead.size)
    dbg(" advance | len: %u", env->state->lookahead.size);
  dbg("\n");
}

#endif

/**
 * Return the lookahead character with index `offset + rel`.
 * If the character is not accessible, advance the position until it is.
 *
 * This "peeks" insofar as it doesn't advance over the requested character – `peek(0)` is equivalent to
 * `lexer->lookahead` if `offset == 0`.
 */
static int32_t peek(Env *env, uint32_t rel) {
#ifdef TREE_SITTER_DEBUG
  debug_peek(env, rel);
#endif
  if (env->state->lookahead.offset + rel < env->state->lookahead.size) return unsafe_peek(env, rel);
  else {
    advance_before(env, rel);
    return PEEK;
  }
}

/**
 * Return the first lookahead character after the `offset` without advancing the position.
 */
static int32_t peek0(Env *env) { return peek(env, 0); }

/**
 * Return the second lookahead character after the `offset` without advancing the position further than the first
 * character.
 */
static int32_t peek1(Env *env) { return peek(env, 1); }

/**
 * Return the third lookahead character after the `offset` without advancing the position further than the second
 * character.
 */
static int32_t peek2(Env *env) { return peek(env, 2); }

/**
 * Test the lookahead character at index `offset + n` for equality.
 */
static bool char_at(Env *env, uint32_t n, int32_t c) {
  return peek(env, n) == c;
}

/**
 * Test the lookahead character at index `offset` for equality.
 */
static bool char0(Env *env, int32_t c) {
  return char_at(env, 0, c);
}

/**
 * Test the lookahead character at index `offset + 1` for equality.
 */
static bool char1(Env *env, int32_t c) {
  return char_at(env, 1, c);
}

/**
 * Test the lookahead character at index `offset + 2` for equality.
 */
static bool char2(Env *env, int32_t c) {
  return char_at(env, 2, c);
}

/**
 * Set the offset to `index`, so that the indexes in future calls to lookahead functions like `char0` are interpreted
 * relative to this new value.
 *
 * Resets `symop` for soundness, even though no rule would continue after advancing over symbolic characters.
 *
 * See 'Lookahead' for an example.
 */
static void reset_lookahead_abs(Env *env, uint32_t abs) {
  dbg("reset: %u\n", abs);
  env->state->lookahead.offset = abs;
  env->symop = 0;
}

static void reset_lookahead_to(Env *env, uint32_t rel) {
  reset_lookahead_abs(env, env->state->lookahead.offset + rel);
}

/**
 * Move `offset` to the end of the consumed lookahead, causing `peek`, `char0` etc. to operate on characters following
 * the current position at the time this function is executed.
 */
static void reset_lookahead(Env *env) {
  reset_lookahead_abs(env, env->state->lookahead.size);
}

/**
 * Return whether the lookahead position has been advanced since starting the run, not considering skipped characters
 * (which are usually whitespace).
 * This is important to decide whether the scanner has to be restarted to emit certain symbols.
 *
 * For example, before starting layouts and generating layout semicolons after newlines, we skip whitespace and mark, so
 * that subsequent symbols start at their non-whitespace boundary instead of before the newline(s).
 * When newline lookahead mode finishes, it can continue directly with this step _only if_ no non-whitespace characters
 * were consumed, otherwise they would be included in the semicolon symbol.
 * We also cannot unconditionally mark after whitespace in newline lookahead mode since there are several potential
 * symbols that can be emitted before skipped whitespace is marked, like layout end, which should not extend beyond
 * newlines.
 */
static bool no_lookahead(Env *env) {
  return env->state->lookahead.size == 0;
}

static uint32_t start_column(Env *env) {
  return env->state->lookahead.size == 0
    ? env->lexer->get_display_column(env->lexer, 8)
    : env->lookahead_column;
}

/**
 * Increment `i` while the predicate is true for the lookahead character at that index (relative to `offset`), advancing
 * the position when `i` points beyond the end of the lookahead buffer.
 * Return the index after the last matching character.
 */
static uint32_t advance_while(Env *env, uint32_t i, bool (*pred)(int32_t)) {
  while (pred(peek(env, i))) { i++; }
  return i;
}

/**
 * Same as `advance_while`, using "not equal to `c`" for the predicate.
 * Stops at EOF.
 */
static uint32_t advance_until_char(Env *env, uint32_t i, int32_t c) {
  while (not_eof(env) && !char_at(env, i, c)) { i++; }
  return i;
}

// --------------------------------------------------------------------------------------------------------
// Context manipulation and conditions
// --------------------------------------------------------------------------------------------------------

static bool has_contexts(Env *env) { return env->state->contexts.size != 0; }

enum { ContextPatternWindow = 64 };

static void push_item_context(Env *env, ContextSort sort, uint32_t indent, uint32_t clauses);
static void compress_context_pattern(Contexts *contexts);
static bool context_pattern_matches(const Contexts *contexts, uint32_t previous, uint32_t current, uint32_t width);
static void expand_context_pattern(Contexts *contexts);

/**
 * Push a layout context onto the stack.
 */
static void push_context(Env *env, ContextSort sort, uint32_t indent) { push_item_context(env, sort, indent, 0); }

static void push_item_context(Env *env, ContextSort sort, uint32_t indent, uint32_t clauses) {
  if (sort == Braces) indent = 0;
  dbg("push: %s %d\n", context_names[sort], indent);
  Contexts *contexts = &env->state->contexts;
  if (contexts->size) {
    Context *last = array_back(contexts);
    if (last->sort == sort && last->clauses == clauses && last->indent == indent && last->count < UINT32_MAX && last->extra_cycles == 0) {
      last->count++;
      compress_context_pattern(contexts);
      return;
    }
  }
  Context ctx = (Context) {.sort = sort, .clauses = clauses, .indent = indent, .count = 1};
  array_push(contexts, ctx);
  compress_context_pattern(contexts);
}

// code-gauge-allow functionCognitiveComplexity -- Bounded pattern search distinguishes extending a run from finding four closed copies.
static void compress_context_pattern(Contexts *contexts) {
  for (uint32_t width = 2; width <= ContextPatternWindow && width < contexts->size; width++) {
    uint32_t current = contexts->size - width;
    Context *marker = array_get(contexts, current - 1);
    bool extending = marker->sort == NoContext && marker->pattern_width == width
      && marker->extra_cycles < UINT32_MAX;
    uint32_t previous = extending ? current - 1 : current;
    if (previous < width || (!extending && current < 3 * width)) continue;
    if (!context_pattern_matches(contexts, previous - width, current, width)) continue;
    if (!extending
        && (!context_pattern_matches(contexts, current - 2 * width, current, width)
            || !context_pattern_matches(contexts, current - 3 * width, current, width))) continue;
    if (extending) {
      contexts->size = current;
      marker->extra_cycles++;
    }
    else {
      contexts->size = current - 2 * width;
      array_push(contexts, ((Context) {.sort = NoContext, .pattern_width = width, .extra_cycles = 3}));
    }
    return;
  }
}

static bool context_pattern_matches(const Contexts *contexts, uint32_t previous, uint32_t current, uint32_t width) {
  for (uint32_t i = 0; i < width; i++) {
    Context a = *array_get(contexts, previous + i);
    Context b = *array_get(contexts, current + i);
    if (a.sort != b.sort || a.clauses != b.clauses || a.indent != b.indent || a.count != b.count
        || a.pattern_width != b.pattern_width || a.extra_cycles != b.extra_cycles
        || (a.sort == NoContext && a.pattern_width > i)) return false;
  }
  return true;
}

static void expand_context_pattern(Contexts *contexts) {
  Context marker = *array_back(contexts);
  uint32_t start = contexts->size - 1 - marker.pattern_width;
  if (marker.extra_cycles == 1) array_pop(contexts);
  else array_back(contexts)->extra_cycles--;
  array_reserve(contexts, contexts->size + marker.pattern_width);
  for (uint32_t i = 0; i < marker.pattern_width; i++) {
    Context context = contexts->contents[start + i];
    array_push(contexts, context);
  }
}

/**
 * Remove a layout context from the stack.
 */
static void pop(Env *env) {
  if (has_contexts(env)) {
    Contexts *contexts = &env->state->contexts;
    while (array_back(contexts)->sort == NoContext) expand_context_pattern(contexts);
    Context *last = array_back(contexts);
    dbg("pop: %s\n", context_names[last->sort]);
    if (last->count > 1) last->count--;
    else array_pop(contexts);
  }
}

static Context current_item(Env *env) {
  for (uint32_t i = env->state->contexts.size; i > 0; i--) {
    Context context = *array_get(&env->state->contexts, i - 1);
    if (context.sort != NoContext) return context;
  }
  return (Context) {.sort = NoContext};
}

static ContextSort current_context(Env *env) { return current_item(env).sort; }

static void set_clauses(Env *env, uint32_t clauses) {
  Context item = current_item(env);
  if (item.sort > Braces || item.clauses == clauses) return;
  pop(env);
  push_item_context(env, item.sort, item.indent, clauses);
}

static bool in_texp(Env *env) {
  ContextSort sort = current_context(env);
  return sort >= TExp && sort <= Guard;
}

static bool is_layout_context(Env *env) {
  return current_context(env) < Braces;
}

/**
 * Decide whether the current context requires generation of layout semicolons.
 * This is true for all layout contexts except for multi-way if, since that uses `|` to start layout elements.
 */
static bool is_semicolon_context(Env *env) {
  return current_context(env) < MultiWayIfLayout;
}

/**
 * Return the indent of the innermost layout context.
 * If there are non-layout contexts at the top of the stack, search downwards.
 */
static uint32_t current_indent(Env *env) {
  for (int32_t i = (int32_t) env->state->contexts.size - 1; i >= 0; i--) {
	Context *cur = array_get(&env->state->contexts, i);
    if (cur->sort < Braces) return cur->indent;
  }
  return 0;
}

static bool indent_less(Env *env, uint32_t indent) {
  return is_layout_context(env) && indent < current_indent(env);
}

static bool indent_lesseq(Env *env, uint32_t indent) {
  return is_layout_context(env) && indent <= current_indent(env);
}

static bool top_layout(Env *env) {
  return env->state->contexts.size == 1 && array_back(&env->state->contexts)->count == 1;
}

static bool in_module_header(Env *env) {
  return current_context(env) == ModuleHeader;
}

/**
 * Return the appropriate symbol to close the given context, or FAIL if it can't be closed.
 */
static Symbol context_end_sym(ContextSort s) {
  switch (s) {
    case TExp:
    case Bracket:
    case Unboxed:
    case Guard:
      return END_TEXP;
    case Braces:
    case Record:
#ifdef HSC_EXT
    case HscBraces:
#endif
      return END_BRACE;
    default:
      return s < Braces ? END : FAIL;
  }
}

// --------------------------------------------------------------------------------------------------------
// Character and lookahead conditions
// --------------------------------------------------------------------------------------------------------

#define NEWLINE_CASES \
  case '\n': \
  case '\r': \
  case '\f'


static bool is_newline(int32_t c) {
  switch (c) {
    NEWLINE_CASES:
      return true;
    default:
      return false;
  }
}

static bool varid_start_char(const int32_t c) { return c == '_' || is_varid_start_char(c); }

static bool identifier_start_char(const int32_t c) { return varid_start_char(c) || is_conid_start_char(c); }

static bool is_id_char(const int32_t c) {
  return c == '_' || c == '\'' || is_identifier_char(c);
}

static bool is_inner_id_char(const int32_t c) {
#ifdef GHC2021_LEXICAL
  return is_id_char(c);
#else
  // TODO hashes only work at the end of identifiers
  return is_id_char(c) || c == '#';
#endif
}

static inline bool ascii_symop_char(int32_t c) {
  static const uint64_t bits[2] = {
    (1ULL << '!') | (1ULL << '#') | (1ULL << '$') | (1ULL << '%') | (1ULL << '&')
      | (1ULL << '*') | (1ULL << '+') | (1ULL << '-') | (1ULL << '.') | (1ULL << '/')
      | (1ULL << ':') | (1ULL << '<') | (1ULL << '=') | (1ULL << '>') | (1ULL << '?'),
    (1ULL << ('@' - 64)) | (1ULL << ('\\' - 64)) | (1ULL << ('^' - 64))
      | (1ULL << ('|' - 64)) | (1ULL << ('~' - 64)),
  };
  return (uint32_t) c < 128 && ((bits[(uint32_t) c >> 6] >> (c & 63)) & 1) != 0;
}

static inline bool symop_char(const int32_t c) {
  return (uint32_t) c < 128 ? ascii_symop_char(c) : is_symop_char(c);
}

/**
 * Advance the position to the first character that's not valid for a symbolic operator, and return that position.
 * If the function has been called before, directly return the cached position.
 *
 * This consumes the entire symop, since the field denotes the length of the string and therefore the last (failing)
 * peek is _beyond_ the end, consuming the last valid char.
 */
#ifdef HSC_EXT
static uint32_t symop_lookahead(Env *env);
#else
static uint32_t symop_lookahead(Env *env) {
  if (env->symop == 0) {
    env->symop = advance_while(env, 0, symop_char);
    if (env->symop > 0)
      dbg("symop: %d, %.*ls\n", env->symop, env->symop, env->state->lookahead.contents + env->state->lookahead.offset);
  }
  return env->symop;
}

#endif

static bool is_symop(Env *env) {
  return symop_lookahead(env) > 0;
}

/**
 * The parser calls `scan` with all symbols declared as valid directly after it encountered an error.
 * The symbol `FAIL` is not used in the grammar, so it can only be valid in this error case.
 */

static bool after_error(Env *env) { return valid(env, FAIL); }

// --------------------------------------------------------------------------------------------------------
// Debug printing
// --------------------------------------------------------------------------------------------------------

#ifdef TREE_SITTER_DEBUG

static const char * space = "<space>";
static const char * newline_char = "\\n";

static const char * show_char(int32_t c) {
  switch (c) {
    NEWLINE_CASES:
      return newline_char;
    case ' ':
    case '\t':
    case '\v':
      return space;
    default:
      return NULL;
  }
}

enum { DebugContextLimit = 16, DebugLookaheadLimit = 64 };

static void debug_context(Context ctx);

static void print_lookahead_chars_from(Env *env, uint32_t start) {
  uint32_t size = env->state->lookahead.size;
  if (start < size) {
    dbg("lookahead from %d: ", start);
    uint32_t end = size - start > DebugLookaheadLimit ? start + DebugLookaheadLimit : size;
    for (; start < end; start++) {
      int32_t c = env->state->lookahead.contents[start];
      const char *s = show_char(c);
      if (s == NULL) dbg("%lc", c);
      else dbg("%s", s);
    }
    if (end < size) dbg("... (%u characters omitted)", size - end);
    dbg("\n");
  }
  else
    dbg("print_lookahead_chars_from: Too large (%d / %d)", start, size);
}

static void debug_contexts(Env *env) {
  uint32_t size = env->state->contexts.size;
  uint32_t start = size > DebugContextLimit ? size - DebugContextLimit : 0;
  if (size == 0) dbg("empty");
  if (start > 0) dbg("... (%u contexts omitted)-", start);
  for (uint32_t i = start; i < size; i++) {
    if (i > start) dbg("-");
    debug_context(*array_get(&env->state->contexts, i));
  }
}

static void debug_context(Context ctx) {
  if (ctx.sort == ModuleHeader) dbg("pre");
  else if (ctx.sort == Braces) dbg("brace");
  else if (ctx.sort == TExp) dbg("texp");
  else {
    if (ctx.sort == DoLayout) dbg("do ");
    else if (ctx.sort == LetLayout) dbg("let ");
    else if (ctx.sort == CaseLayout) dbg("case ");
    else if (ctx.sort == MultiWayIfLayout) dbg("if ");
    else if (ctx.sort == QuoteLayout) dbg("quote ");
    dbg("%d", ctx.indent);
  }
  if (ctx.count > 1) dbg("*%u", ctx.count);
  if (ctx.extra_cycles) dbg("[repeat %u +%u]", ctx.pattern_width, ctx.extra_cycles);
}

static void debug_newline(Env *env) {
  switch (env->state->newline.state) {
    case NInactive:
      dbg("no");
      break;
    case NInit:
      dbg("init");
      break;
    case NProcess:
      dbg("process");
      break;
    case NResume:
      dbg("resume");
      break;
  }
  if (env->state->newline.state != NInactive) dbg(" %d %s", env->state->newline.indent, token_names[env->state->newline.end]);
  if (env->state->newline.eof) dbg(" [eof]");
  if (env->state->newline.no_semi) dbg(" [no_semi]");
  if (env->state->newline.skip_semi) dbg(" [skip_semi]");
  if (env->state->newline.unsafe) dbg(" [unsafe]");
}

/**
 * Produce a comma-separated string of valid symbols.
 */
static void debug_valid(Env *env, const bool *syms) {
  if (after_error(env)) {
    dbg("all");
    return;
  }
  bool fst = true;
  for (Symbol i = FAIL; i <= UPDATE; i++) {
    if (syms[i]) {
      if (!fst) dbg(",");
      dbg("%s", sym_names[i]);
      fst = false;
    }
  }
}

static void debug_init(Env *env) {
  setlocale(LC_ALL, "C.UTF-8");
  dbg("\n");
  dbg("state:\n  syms = ");
  debug_valid(env, env->symbols);
  dbg("\n  contexts = ");
  debug_contexts(env);
  dbg("\n  newline = ");
  debug_newline(env);
  dbg("\n");
}

static void debug_finish(Env *env, Symbol result) {
  dbg("result: ");
  if (result) dbg("%s, ", sym_names[result]);
  else dbg("<skipped>, ");
  if (env->debug.marked == -1) dbg("%d", column(env));
  else dbg("%s@%d", env->debug.marked_by, env->debug.marked);
  dbg("\n\n");
  if (env->state->lookahead.size > 0) print_lookahead_chars_from(env, 0);
}

#endif

// --------------------------------------------------------------------------------------------------------
// Lookahead
// --------------------------------------------------------------------------------------------------------

/**
 * Check if lookahead contains the string `s` starting at position `offset + start`.
 * This advances only over matching characters.
 */
static bool seq_from(Env *env, const char *restrict s, uint32_t start) {
  uint32_t i = 0;
  for (; s[i] != '\0'; i++) {
    if (peek(env, start + i) != (unsigned char) s[i]) return false;
  }
  peek(env, start + i);
  return true;
}

/**
 * Check if lookahead contains the string `s` starting at position `offset`.
 */
static bool seq(Env *env, const char *restrict s) {
  return seq_from(env, s, 0);
}

/**
 * Advance until the next newline or EOF, used to consume the body of a comment.
 */
static void take_line(Env *env) {
  while (not_eof(env) && !is_newline(PEEK)) S_ADVANCE;
}

static bool is_space_char_or_tab(int32_t c) {
  return c == '\t' || is_space_char(c);
}

static bool is_space_or_tab(int32_t c) {
  return c == ' ' || c == '\t';
}

static bool is_whitespace_char(int32_t c) {
  return is_space_char_or_tab(c) || is_newline(c);
}

#ifndef HSC_EXT
/**
 * Advance until the next newline or EOF, used to consume the body of a cpp directive.
 * Escaped newlines are treated as line continuations, which allow spaces and tabs between backslash and newline.
 */
// code-gauge-allow functionCognitiveComplexity -- Escaped newlines distinguish each lexical newline and closing-token case.
static void take_line_escaped_newline(Env *env) {
  for (;;) {
    while (not_eof(env) && !is_newline(PEEK) && PEEK != '\\') S_ADVANCE;
    if (PEEK == '\\') {
      S_ADVANCE;
      if (is_space_or_tab(PEEK)) {
        while (is_space_or_tab(PEEK)) S_ADVANCE;
        if (is_newline(PEEK)) S_ADVANCE;
      }
      else S_ADVANCE;
    }
    else return;
  }
}

#endif

/**
 * Skip the lexer until the following character is neither space nor tab.
 * Return whether any characters were skipped.
 */
static bool skip_space(Env *env) {
  if (!is_space_char_or_tab(PEEK)) return false;
  S_SKIP;
  while(is_space_char_or_tab(PEEK)) S_SKIP;
  return true;
}

/**
 * Skip the lexer until the following character is not a newline.
 * Return whether any characters were skipped.
 */
static bool skip_newlines(Env *env) {
  if (!is_newline(PEEK)) return false;
  S_SKIP;
  while(is_newline(PEEK)) S_SKIP;
  return true;
}

typedef enum {
  NoSpace,
  Indented,
  BOL,
} Space;

/**
 * Alternate between skipping space and newlines, and return which was seen last.
 * This does not use the lookahead buffer, but directly accesses the lexer.
 * Only to be used when it is certain that no whitespace has been copied to the buffer by previous steps, and that no
 * previous characters should be included in the range of non-zero-width symbol.
 */
static Space skip_whitespace(Env *env) {
  Space space = NoSpace;
  while (true) {
    if (skip_space(env)) space = Indented;
    else if (skip_newlines(env)) space = BOL;
    else return space;
  };
}

/**
 * Ensure that the character after a keyword like `module` is not a character that would change its meaning to be an
 * identifier.
 */
static bool token_end(int32_t c) { return !is_inner_id_char(c); }

/**
 * Check if lookahead contains the string `s` starting at position `offset + start`, followed by a non-id character.
 * See `seq`.
 */
static bool token_from(Env *env, const char *restrict s, uint32_t start) {
  uint32_t i = 0;
  for (; s[i] != '\0'; i++) {
    if (peek(env, start + i) != (unsigned char) s[i]) return false;
  }
  return token_end(peek(env, start + i));
}

/**
 * `token_from` at the current offset.
 */
static bool token(Env *env, const char *restrict s) {
  return token_from(env, s, 0);
}

/**
 * Check if lookahead contains any of the strings in `tokens` starting at position `offset + start`, followed by a
 * non-id character.
 */
#ifndef HSC_EXT
static bool any_token_from(Env *env, size_t n, const char * tokens[], uint32_t start) {
  for (size_t i = 0; i < n; i++) {
    if (token_from(env, tokens[i], start)) return true;
  }
  return false;
}
#endif

static bool uninitialized(Env *env) { return !env->state->initialized && !has_contexts(env); }

static uint32_t conid(Env *env) {
  if (!is_conid_start_char(peek0(env))) return 0;
  return advance_while(env, 1, is_inner_id_char);
}

typedef enum {
  NoQualifiedName,
  QualifiedTarget,
  QualifiedConid,
} QualifiedName;

static QualifiedName qualified_name(Env *env, bool (*name)(Env *)) {
  bool qualified = false;
  while (true) {
    uint32_t end = conid(env);
    if (end == 0) break;
    if (!char_at(env, end, '.')) {
      if (qualified) return QualifiedConid;
      else break;
    }
    qualified = true;
    reset_lookahead_to(env, end + 1);
    if (name(env)) return true;
  }
  return NoQualifiedName;
}

static bool odd_backslashes_before(Env *env, int32_t index);
static uint32_t take_multiline_string_literal(Env *env);
static bool is_string_gap_space(int32_t c);

static uint32_t take_string_literal(Env *env) {
  if (seq(env, "\"\"\"")) return take_multiline_string_literal(env);
  uint32_t end = 1;
  while (true) {
    end = advance_until_char(env, end, '"') + 1;
    if (is_eof(env) || !odd_backslashes_before(env, (int) end - 2)) return end;
  }
}

static bool odd_backslashes_before(Env *env, int32_t index) {
  bool odd = false;
  while (index >= 0 && unsafe_peek(env, (uint32_t) index) == '\\') {
    odd = !odd;
    index--;
  }
  return odd;
}

static uint32_t take_multiline_string_literal(Env *env) {
  uint32_t end = 3;
  while (not_eof(env)) {
    if (seq_from(env, "\"\"\"", end)) return end + 3;
    if (char_at(env, end, '\\')) {
      int32_t escaped = peek(env, ++end);
      if (is_string_gap_space(escaped)) end = advance_while(env, end, is_string_gap_space);
      else if (escaped == '^') {
        int32_t control = peek(env, end + 1);
        if (control >= '@' && control <= '_') end++;
      }
    }
    end++;
  }
  return end;
}

static bool is_string_gap_space(int32_t c) {
  return is_space_char(c) || (c >= '\t' && c <= '\r') || c == 0x85 || c == 0x2028 || c == 0x2029;
}

/**
 * Advance before the single quote that validly ends a character literal.
 * If there is none, return 1.
 * Either the first character is a backslash, or the second character is a single quote.
 *
 * A single quote followed by backslash is a char unless it was part of a varid, in which case the backslash is a
 * lambda.
 * The caller must make sure to lex varids beforehand.
 */
static uint32_t take_char_literal(Env *env) {
  if (char1(env, '\\')) return advance_until_char(env, 2, '\'') + 2;
  else return char_at(env, 2, '\'') ? 3 : 1;
}

// --------------------------------------------------------------------------------------------------------
// Lookahead: CPP
// --------------------------------------------------------------------------------------------------------

typedef enum {
  CppNothing,
  CppStart,
  CppElse,
  CppEnd,
  CppOther,
} CppDirective;

static const char *cpp_tokens_start[3] = {
  "if",
  "ifdef",
  "ifndef",
};

#ifndef HSC_EXT
static bool cpp_cond_start(Env *env, uint32_t start) {
  return any_token_from(env, 3, cpp_tokens_start, start);
}
#endif

static const char *cpp_tokens_else[4] = {
  "else",
  "elif",
  "elifdef",
  "elifndef",
};

#ifndef HSC_EXT
static bool cpp_cond_else(Env *env, uint32_t start) {
  return any_token_from(env, 4, cpp_tokens_else, start);
}
#endif

#ifndef HSC_EXT
static bool cpp_cond_end(Env *env, uint32_t start) { return token_from(env, "endif", start); }
#endif

static const char *cpp_tokens_other[] = {
  "define",
  "undef",
  "include",
  "pragma",
  "error",
  "warning",
  "line",
#ifdef HSC_EXT
  "let",
  "def",
#endif
};

#ifndef HSC_EXT
static bool cpp_directive_other(Env *env, uint32_t start) {
  return
    any_token_from(env, sizeof(cpp_tokens_other) / sizeof(cpp_tokens_other[0]), cpp_tokens_other, start)
    ||
    // A hash followed by nothing but whitespace is CPP.
    // If non-whitespace follows whitespace, it is a parse error, unless we're in a brace layout; then it is a varsym.
    // Complete overkill to parse this, but eh!
    is_newline(peek(env, start))
    ||
    // shebang for scripts
    (char1(env, '!') && uninitialized(env))
    ;
}
#endif

#ifdef HSC_EXT
static CppDirective hsc_cpp_directive(Env *env);
static void hsc_take_cpp(Env *env);
#endif

static CppDirective cpp_directive(Env *env) {
#ifdef HSC_EXT
  return hsc_cpp_directive(env);
#else
  if (!char0(env, '#')) return CppNothing;
  uint32_t start = advance_while(env, 1, is_space_char_or_tab);
  if (cpp_cond_start(env, start)) return CppStart;
  else if (cpp_cond_else(env, start)) return CppElse;
  else if (cpp_cond_end(env, start)) return CppEnd;
  else if (cpp_directive_other(env, start)) return CppOther;
  else return CppNothing;
#endif
}

// --------------------------------------------------------------------------------------------------------
// Starting layouts
// --------------------------------------------------------------------------------------------------------

/**
 * Opening and closing braces are always followed by a command (`grammar/util.js`), so this can unconditionally push a
 * context.
 * See `grammar/externals.js` for more.
 *
 * Note: This is not related to regular brace layouts, which are handled by `start_layout`!
 * Aside from layouts, braces are also used for records and inferred type variables, where indentation is also ignored!
 * Therefore, we add a context to skip steps like semicolon generation.
 *
 * Check out some examples in the tests:
 * - data: record zero indent
 * - type decl: inferred quantifier at column 0
 */
static Symbol start_brace(Env *env) {
  if (valid(env, START_BRACE)) {
    push_context(env, Record, 0);
    return finish(START_BRACE, "start_brace");
  }
  return FAIL;
}

/**
 * See `start_brace`.
 */
static Symbol end_brace(Env *env) {
  if (valid(env, END_BRACE) && (current_context(env) == Record
#ifdef HSC_EXT
      || current_context(env) == HscBraces
#endif
      )) {
    pop(env);
    return finish(END_BRACE, "end_brace");
  }
  return FAIL;
}

static Symbol valid_layout_start_sym(Env *env) {
  // Few scans start a layout, so this rejects the others with a single comparison.
  static const bool none[END - START];
  if (memcmp(env->symbols + START, none, sizeof(none)) == 0) return FAIL;
  Symbol symbol = START;
  while (!valid(env, symbol)) symbol++;
  return symbol;
}

/**
 * Map `Symbol` to `ContextSort`.
 */
static ContextSort layout_sort(Symbol s) {
  switch (s) {
    case START_DO:
      return DoLayout;
    case START_CASE:
      return CaseLayout;
    case START_IF:
      return MultiWayIfLayout;
    case START_LET:
      return LetLayout;
    case START_QUOTE:
      return QuoteLayout;
    case START_GADT:
      return GadtLayout;
    default:
      return DeclLayout;
  }
}

typedef struct {
  Symbol sym;
  ContextSort sort;
  // Whether the layout belongs to a `where`.
  bool clause;
} StartLayout;

/**
 * Determine whether the layout sort corresponding to the potentially valid symbol can start at this position.
 * If the context stack is `uninitialized`, the first layout is added by `process_token_init`.
 * In newline processing mode, brace layouts cannot be started because there may be comments before the brace that need
 * to be emitted first.
 * Regular `if/then/else` conditionals are always valid at the same position as multi-way if layouts.
 * If we were to unconditionally start a layout when START_IF is valid, it would never be possible to parse the former,
 * so this skips that layout sort unless the `Lexed` token is `LBar`.
 */
static StartLayout valid_layout_start(Env *env, Lexed next) {
  StartLayout start = {.sym = valid_layout_start_sym(env), .sort = NoContext};
  if (uninitialized(env) || start.sym == FAIL) return start;
  ContextSort sort = layout_sort(start.sym);
  start.clause = sort == DeclLayout;
  switch (next) {
    case LBar:
      break;
    case LBraceOpen:
      if (newline_active(env)) return start;
      sort = Braces;
      start.sym = START_EXPLICIT;
      break;
    default:
      if (sort == MultiWayIfLayout) return start;
      break;
  }
  start.sort = sort;
  return start;
}

/**
 * If the current context is a brace layout, any indent is legal for a new layout.
 * So it is for a declaration quote layout, which ends only at `|]`, so that its body may start at the left margin.
 * Otherwise, compare with the indent of the current context.
 * Since starting layouts is allowed in tuple expressions, we look at the last real indent, skipping over `TExp`s, using
 * 0 if none exists (which should never be the case).
 *
 * According to the docs for `NondecreasingIndentation`, the rule is that a nested context may start at the same column
 * _if the enclosing context is a do expression_.
 * From experimental evidence, it appears though that this is the other way round – a do expression within, say, a case
 * alt can start at the same level as the case layout.
 */
static bool indent_can_start_layout(Env *env, ContextSort sort, uint32_t indent) {
  if (current_context(env) == Braces || current_context(env) == Record || sort == QuoteLayout) return true;
  uint32_t cur = current_indent(env);
  return (indent > cur || (indent == cur && sort == DoLayout));
}

/**
 * Start the given layout if the position allows it:
 *
 * - If the current context is `ModuleHeader`, the layout must be the `where` after `module`, so any indent is valid.

 * - If the new layout is a brace layout, legal indent is technically required, but we can be lenient since there's no
 *   other way to interpret an opening brace after a layout opener.
 *   However, we need to mark to include the brace in the range to create a terminal (see `grammar/externals.js` for
 *   why).
 *
 * - Otherwise, examine indent.
 */
static Symbol start_layout(Env *env, const StartLayout start, uint32_t indent, const char * restrict desc) {
  const bool module_header = in_module_header(env);
  if (module_header) pop(env);
  if (start.sort == Braces) MARK("start_layout brace");
  else if (!module_header && !indent_can_start_layout(env, start.sort, indent)) return FAIL;
  if (start.clause) set_clauses(env, current_item(env).clauses | WhereClause);
  push_context(env, start.sort, indent);
  return finish(start.sym, desc);
}

/**
 * After `if`, anything but a bar starts the condition of a conditional.
 */
static Symbol start_condition(Env *env, Lexed next) {
  if (!valid(env, START_CONDITION) || next == LBar) return FAIL;
  push_context(env, Guard, 0);
  return finish(START_CONDITION, "condition");
}

static Symbol start_layout_interior(Env *env, Lexed next) {
  SEQ(start_condition(env, next));
  StartLayout start = valid_layout_start(env, next);
  if (start.sort == NoContext) return FAIL;
  return start_layout(env, start, start_column(env), "interior");
}

/**
 * The indent of a layout started at the beginning of a line is determined by `newline_lookahead`, so this does not have
 * to compute it.
 */
static Symbol start_layout_newline(Env *env) {
  SEQ(start_condition(env, env->state->newline.end));
  StartLayout start = valid_layout_start(env, env->state->newline.end);
  if (start.sort == NoContext) return FAIL;
  Symbol result = start_layout(env, start, env->state->newline.indent, "newline");
  if (result != FAIL) env->state->newline.no_semi = true;
  return result;
}

#ifdef HSC_EXT
#define HASH_WIDTH 2
#else
#define HASH_WIDTH 1
#endif

static bool parenthesized_label(Env *env);
static bool hash_section(TSLexer *lexer);

/**
 * Decide whether the hash right after an opening parenthesis opens an unboxed tuple, consuming it if so.
 * The grammar does not know which extensions are enabled, so `(#` opens an unboxed tuple unless a symbolic operator like
 * in `(#)` or `(#.)`, a label like in `(#Name)`, or the rest of a section like `(# pan 1)` follows, which lets operator
 * sections and labels parse as well.
 */
static bool unboxed_start(Env *env) {
  for (uint32_t i = 0; i < HASH_WIDTH; i++) if (!char_at(env, i, '#')) return false;
  int32_t next = peek(env, HASH_WIDTH);
  TSLexerCheckpoint after_hash;
  env->lexer->get_checkpoint(env->lexer, &after_hash);
  bool result = true;
  if (next == '#') {
    int32_t after = peek(env, 2 * HASH_WIDTH);
    result = after == ')' || after == '"' || is_id_char(after);
  }
  // A single bar starts a sum like `(#|x #)`, unless it belongs to the operator of a section like `(#| x)`.
  else if (next == '|' && !symop_char(peek(env, HASH_WIDTH + 1))) result = !hash_section(env->lexer);
  else if (next == ')' || symop_char(next) || varid_start_char(next)) result = false;
  // These checks advance the lexer without recording the characters, which is safe because the run ends with
  // either symbol.
  else if (is_id_char(next) || next == '"') result = !parenthesized_label(env);
  else if (next == ' ') result = !hash_section(env->lexer);
  if (result) env->lexer->mark_end_at(env->lexer, &after_hash);
  return result;
}

static Symbol unboxed_end(Env *env) {
  advance_over(env, HASH_WIDTH);
  MARK("unboxed end");
  pop(env);
  return UNBOXED_END;
}

/**
 * A label like `#name` or `#"name"` is lexed by the grammar.
 */
static bool label_start(Env *env) {
  int32_t next = peek(env, HASH_WIDTH);
  return is_id_char(next) || next == '"';
}

static bool layouts_in_texp(Env *env);

/**
 * The clauses of a declaration decide only whether a token ends a layout for the sake of an enclosing tuple expression,
 * see `end_layout_bar` and `end_layout_equals`, so most declarations need no token for the start of their body.
 */
static bool body_matters(Env *env) {
  ContextSort sort = current_context(env);
  return (sort != DeclLayout && sort != GadtLayout) || layouts_in_texp(env);
}

/**
 * See `token_end_layout_texp`.
 */
static Symbol texp_context(Env *env) {
  if (valid(env, START_BODY) && body_matters(env)) {
    set_clauses(env, current_item(env).clauses | BodyClause);
    return finish(START_BODY, "body");
  }
  // After `if`, the next token decides, see `start_condition`.
  if (valid(env, START_CONDITION) && !valid(env, START_IF)) {
    push_context(env, Guard, 0);
    return finish(START_CONDITION, "texp_context");
  }
  // Both are valid right after an opening parenthesis, so the run ends with one of them.
  if (valid(env, UNBOXED_START) && unboxed_start(env)) {
    push_context(env, Unboxed, 0);
    return UNBOXED_START;
  }
  if (valid(env, START_TEXP)) {
    push_context(env, TExp, 0);
    return finish(START_TEXP, "texp_context");
  }
  else if (valid(env, START_BRACKET)) {
    env->state->quoter = false;
    push_context(env, Bracket, 0);
    return finish(START_BRACKET, "texp_context");
  }
  else if (valid(env, START_GUARD)) {
    set_clauses(env, (current_item(env).clauses | GuardClause) & ~BodyClause);
    push_context(env, Guard, 0);
    return finish(START_GUARD, "texp_context");
  }
  else if (valid(env, END_TEXP) && in_texp(env)) {
    pop(env);
    return finish(END_TEXP, "texp_context");
  }
  else return FAIL;
}

// --------------------------------------------------------------------------------------------------------
// Ending layouts
// --------------------------------------------------------------------------------------------------------

static Symbol end_layout_unchecked(Env *env, const char *restrict desc) {
  if (current_context(env) == Braces) return FAIL;
  pop(env);
  return finish(END, desc);
}

/**
 * If a layout end is valid at this position, pop a context and succeed with layout end.
 */
static Symbol end_layout(Env *env, const char *restrict desc) {
  if (valid(env, END) && is_layout_context(env)) return end_layout_unchecked(env, desc);
  else return FAIL;
}

/**
 * Explicit brace layouts need a dedicated symbol, see `_cmd_layout_start_explicit` for an explanation.
 * Includes the brace in the range.
 */
static Symbol end_layout_brace(Env *env) {
  if (valid(env, END_EXPLICIT) && current_context(env) == Braces) {
    advance_over(env, 0);
    MARK("end_layout_brace");
    pop(env);
    return finish(END_EXPLICIT, "brace");
  }
  else return FAIL;
}

/**
 * End a layout based on indent decrease.
 *
 * If the indent of the current line is smaller than the indent of the current layout, we end the layout in most cases.
 * Exceptions are:
 *
 * - Brace layouts
 * - Outside GHC2021, the top-level layout accepts a smaller indent instead of ending.
 */
static Symbol end_layout_indent(Env *env) {
  if (valid(env, END) && indent_less(env, env->state->newline.indent)) {
    if (top_layout(env)) {
#ifdef GHC2021_LEXICAL
      return end_layout_unchecked(env, "dedented module");
#else
      array_back(&env->state->contexts)->indent = env->state->newline.indent;
      return update_state("end top layout");
#endif
    }
    else {
      env->state->newline.skip_semi = false;
      return end_layout_unchecked(env, "indent");
    }
  }
  return FAIL;
}

/**
 * Whether the next token starts a line at or before the indent of a nested layout.
 */
static bool at_item_start(Env *env) {
  return newline_active(env) && is_semicolon_context(env) && !top_layout(env)
    && indent_lesseq(env, env->state->newline.indent);
}

static bool pending_layout_semicolon(Env *env) {
  return is_semicolon_context(env)
    && !(env->state->newline.no_semi || env->state->newline.skip_semi)
    && indent_lesseq(env, env->state->newline.indent)
    && !valid(env, START_IF);
}

/**
 * No item of a nested layout starts with an infix operator, so one at the start of an item ends the layout:
 *
 * a :: IO Int
 * a = do a <- pure 5
 *        pure a
 *        >>= pure
 *
 * The entire `do` block becomes the left operand of the `>>=`.
 * The same applies for `infix` id operators.
 *
 * An explicit semicolon starts an item as well: `do a; b; >> c`.
 *
 * It doesn't apply to multi-way if layouts, because those don't use semicolons.
 */
static Symbol end_layout_infix(Env *env) {
  if (env->state->newline.skip_semi && is_semicolon_context(env) && !top_layout(env)) {
    env->state->newline.skip_semi = false;
    return end_layout(env, "symop after semicolon");
  }
  return at_item_start(env) ? end_layout(env, "symop at item start") : FAIL;
}

/**
 * A case alt can have a `where` clause attached to it, so a case layout is ended by a `where` only if its indent is
 * equal to or smaller than the layout indent.
 *
 * A `do` or `if` cannot have a `where`, so they are always terminated.
 *
 * There can be multiple successive `where` clauses. If a `case` is followed by two of them, the first one attaches to
 * the last alternative, so the clauses of the item tell that the second one has to end the `case` layout.
 *
 * > f x = case x of
 * >   a -> b
 * >     where b = c
 * >    where c = 1
 */
static Symbol end_layout_where(Env *env) {
  Context item = current_item(env);
  bool ends = item.sort == DoLayout || item.sort == MultiWayIfLayout
    || (item.sort == CaseLayout && (item.clauses & WhereClause))
    || at_item_start(env);
  return ends ? end_layout(env, "where") : FAIL;
}

/**
 * Ending layouts with `in` heavily relies on parse errors in GHC, so this is difficult.
 * The heuristic here is that if `in` is not valid (i.e. a parse error), we pop any layout.
 *
 * Take the example of some inline layouts in a let decl:
 * `let a = case a of a -> do a in a`
 * The `do` and `case` layouts have valid `END` symbols at the `in`, but `in` itself is not valid as long as the `case`
 * hasn't reduced, so we pop until we find `IN`.
 *
 * This isn't enough though, since `let` also opened a layout that ends here, so we have to test for that explicitly.
 *
 * Note that this doesn't allow the `in` of a nested `let` to close the outer `let`, since the `END` for that isn't
 * valid before the inner `let` has reduced.
 */
static Symbol end_layout_in(Env *env) {
  if (valid(env, END) && (!valid(env, IN) || current_context(env) == LetLayout)) return end_layout(env, "in");
  return FAIL;
}

/**
 * For GADT constructor layouts.
 */
static Symbol end_layout_deriving(Env *env) {
  return current_context(env) == GadtLayout ? end_layout(env, "deriving") : FAIL;
}

/**
 * Return `true` if there is a context of a bracket or guard on the stack and only layouts above it.
 * A declaration quote layout ends only at `|]`, so neither it nor a layout nested in it can be ended by a token that
 * closes a tuple expression outside the quote, like the `=` in `($([d| f = 1 |]))`.
 */
static bool layouts_in_texp(Env *env) {
  if (!is_layout_context(env)) return false;
  for (int32_t i = (int32_t) env->state->contexts.size - 1; i >= 0; i--) {
    ContextSort sort = array_get(&env->state->contexts, i)->sort;
    if (sort == QuoteLayout) return false;
    if (sort >= Braces && sort <= Guard) return true;
    if (sort > Guard && sort != NoContext) break;
  }
  return false;
}

/**
 * Tuple expressions are constructs that syntactically delimit their contents in an unambiguous way that makes parsing
 * a lot easier.
 * In GHC, this concept is used to classify productions like view patterns and annotated expressions.
 * For us, unfortunately, it also means that there are significantly more circumstances in which layouts can be ended by
 * parse errors.
 *
 * In practice, it means that expression layouts can be closed by commas, vertical bars and closing brackets and parens
 * when they are elements in a list or tuple-like construct:
 *
 * (case a of a -> a, do a; a, if | a -> a | a -> a)
 * [case a of a -> a | a <- a]
 *
 * We encode this as the context sorts `TExp`, `Bracket` and `Unboxed`, which are pushed and popped at opening and closing
 * brackets.
 *
 * Guards and the heads of conditionals and `case` have similar characteristics, so they push `Guard`:
 *
 * > a = case a of
 * >   a | let a = a -> a
 *
 * Here the let layout must be ended by parse error, so we start a guard context at the bar and end it at the arrow.
 */
static Symbol token_end_layout_texp(Env *env) {
  return (valid(env, END) && layouts_in_texp(env)) ? end_layout(env, "texp") : FAIL;
}

static bool is_alternative(const Context *item) {
  return item->sort == CaseLayout || item->sort == MultiWayIfLayout;
}

static bool expects_no_arrow(const Context *item) {
  return item->sort == LetLayout || item->sort == DoLayout || (is_alternative(item) && (item->clauses & BodyClause));
}

/**
 * Whether the layouts of the current item are in the guard of an alternative, whose arrow has to end them.
 * The parse state does not tell the arrow of the alternative from others after an expression.
 */
static bool layout_in_guard(Env *env) {
  Contexts *contexts = &env->state->contexts;
  uint32_t i = contexts->size;
  while (i > 0 && expects_no_arrow(array_get(contexts, i - 1))) i--;
  if (i == contexts->size || i < 2 || array_get(contexts, i - 1)->sort != Guard) return false;
  Context *item = array_get(contexts, i - 2);
  // Braces do not tell whether they contain alternatives, but an arrow after a guard is only valid there.
  return (is_alternative(item) || item->sort == Braces) && (item->clauses & (GuardClause | BodyClause)) == GuardClause;
}

static bool lambda_start(Env *env);
static bool annotation_start(Env *env);
static bool annotation_end(Env *env, Lexed next);

/**
 * The arrows of lambdas and types do not end a layout in a guard, so this records in which part of a lambda the next
 * token is, and whether it is in the type of an annotation:
 *
 * > case x of a | let f :: Int -> Int; f = \y -> y -> f a
 */
static Symbol arrow_in_guard(Env *env, Lexed next) {
  uint32_t clauses = has_contexts(env) ? array_back(&env->state->contexts)->clauses : 0;
  if (next != LArrow && !char0(env, '\\') && !annotation_start(env) && !(clauses & (LambdaArrow | Annotation))) return FAIL;
  if (!layout_in_guard(env)) return FAIL;
  uint32_t updated = clauses;
  if (annotation_start(env)) updated = (clauses & ~LambdaArrow) | Annotation;
  else if (clauses & Annotation) {
    if (annotation_end(env, next)) updated = clauses & ~Annotation;
  }
  else if (next == LArrow) {
    if (clauses & LambdaHead) updated = (clauses & ~LambdaHead) | LambdaArrow;
  }
  else if (clauses & LambdaArrow) updated = clauses & ~LambdaArrow;
  else if (lambda_start(env)) updated = clauses | LambdaHead;
  if (updated == clauses) return FAIL;
  set_clauses(env, updated);
  return update_state("arrow in guard");
}

static bool annotation_start(Env *env) {
  return char0(env, 0x2237) || (char0(env, ':') && char1(env, ':') && !symop_char(peek2(env)));
}

static bool annotation_end(Env *env, Lexed next) {
  return next == LEquals || char0(env, 0x2190) || (char0(env, '<') && char1(env, '-') && !symop_char(peek2(env)));
}

static bool lambda_start(Env *env) {
  if (!char0(env, '\\') || symop_lookahead(env) != 1) return false;
  uint32_t start = advance_while(env, 1, is_space_char_or_tab);
  return !token_from(env, "case", start) && !token_from(env, "cases", start);
}

/**
 * A bar starts the guards after the head of the current item, or continues them. Otherwise it belongs to an outer
 * construct:
 *
 * > f x | g x = case x of a -> a | otherwise = x
 * > [a | let b = c | d <- e]
 *
 * In declarations, it can also separate constructors, which only an enclosing tuple expression rules out.
 */
static Symbol end_layout_bar(Env *env) {
  Context item = current_item(env);
  bool guards = item.clauses & GuardClause ? !(item.clauses & WhereClause) : !(item.clauses & BodyClause);
  switch (item.sort) {
    case DoLayout:
      return end_layout(env, "bar");
    case CaseLayout:
    case LetLayout:
      return guards ? FAIL : end_layout(env, "bar");
    case DeclLayout:
    case GadtLayout:
      return guards ? FAIL : token_end_layout_texp(env);
    default:
      return FAIL;
  }
}

/**
 * The `=` after the head of a binding, as in `let x :: Int = 1`, does not end the binding's layout, but another one does:
 *
 * > f x | let a = x = a
 */
static Symbol end_layout_equals(Env *env) {
  Context item = current_item(env);
  bool binding = item.sort == LetLayout || item.sort == DeclLayout;
  return binding && !(item.clauses & BodyClause) ? FAIL : token_end_layout_texp(env);
}

/**
 * A newline before `|]` at or right of the quote layout's indent separates the quote's declarations, as in
 * `[d|\na = a\n|]` at the top level, so after ending the quote layout it must not also produce a semicolon in the
 * enclosing layout.
 */
static Symbol end_layout_quote(Env *env) {
  const bool quote = current_context(env) == QuoteLayout;
  Symbol result = end_layout(env, "quote bracket");
  if (result != FAIL && quote && newline_active(env)) env->state->newline.no_semi = true;
  return result;
}

static Symbol force_end_context(Env *env) {
  while (has_contexts(env)) {
    ContextSort ctx = current_context(env);
    Symbol s = context_end_sym(ctx);
    pop(env);
    if (s != FAIL && valid(env, s)) return finish(s, "force_end_context");
    // The layouts around an unclosed bracket cannot end before error recovery has dealt with it. Ending them here would
    // start a recovery for each, which takes quadratic time for nested brackets.
    if (s == END_TEXP || s == END_BRACE) return FAIL;
  }
  return FAIL;
}

// --------------------------------------------------------------------------------------------------------
// Operators
// --------------------------------------------------------------------------------------------------------

/**
 * Opening tokens are a class of characters that may immediately follow prefix operators like bang pattern `!` or type
 * application `@`.
 */
static bool opening_token(Env *env, uint32_t i) {
  int32_t c = peek(env, i);
  switch (c) {
    case 0x27e6: // ⟦
    case 0x2987: // ⦇
    case '(':
    case '[':
    case '"':
      return true;
    case '{':
      return peek(env, i + 1) != '-';
    default:
      // Includes single quote
      return is_id_char(c);
  }
}

/**
 * Test for reserved operators of two characters.
 */
static bool valid_symop_two_chars(int32_t first_char, int32_t second_char) {
  switch (first_char) {
    case '=':
      return second_char != '>';
    case '<':
      return second_char != '-';
    case ':':
      return second_char != ':';
    default:
      return true;
  }
}

/**
 * If a prefix operator is not followed by an opening token, it may still be a valid varsym.
 */
static Lexed lex_prefix(Env *env, Lexed t) {
  return opening_token(env, 1) ? t : LSymop;
}

/**
 * If a splice operator is not followed by an opening token, it may still be a valid varsym.
 * We only allow variables and parenthesized expressions for performance reasons, though.
 */
static Lexed lex_splice(int32_t c) {
  return varid_start_char(c) || c == '(' ? LDollar : LSymop;
}

static Lexed lex_single_symop(Env *env, int32_t c1);
static Lexed lex_double_symop(Env *env, int32_t c1);

#ifdef HSC_EXT
static Lexed lex_hsc_hash(Env *env);
#endif

/**
 * Lex special occurrences of symbolic operator characters, or declare a valid operator.
 *
 * For the dot:
 *
 * - Two dots: `..`: Only used for arithmetic sequences (`[a..10]`).
 *   These conflict with record field projection (`[a.b, c]`) and infix operators (`[a..+b]`), and it's too hard to
 *   disambiguate them without this special rule.
 *
 * - Tight dot `a.b.c`: A regular tight op, but it has to get a separate symbol from qualified module dots since those
 *   can be followed by symops.
 *
 * - Prefix dot `(.a)`: A regular prefix op, for record dot field selectors.
 *
 * - Qualified dot `A.B.c`, `A.B.C`, `A.B.+`: Used primarily for qualified modules, but needs to be accepted for field
 *   selectors as well due to ambiguity.
 *   This is not a regular tight op since it needs to allow symops and conid.
 */
static Lexed lex_symop(Env *env) {
#ifdef HSC_EXT
  if (peek0(env) == '#') return lex_hsc_hash(env);
#endif
  uint32_t len = symop_lookahead(env);
  if (len == 0) return LNothing;
  int32_t c1 = unsafe_peek(env, 0);
  if (len == 1) return lex_single_symop(env, c1);
  if (len == 2) return lex_double_symop(env, c1);
  if (c1 == '.') return LDotSymop;
  if (c1 == '-' && len == 3 && seq(env, "->.")) return LLArrow;
  return LSymop;
}

// code-gauge-allow functionNcss -- Each symbolic character has a separate token classification.
static Lexed lex_single_symop(Env *env, int32_t c1) {
  switch (c1) {
    case '?':
      // A `?` can be the head of an implicit parameter, if followed by a varid.
      return varid_start_char(peek1(env)) ? LNothing : LSymop;
    case '#':
      if (char1(env, ')')) return LUnboxedClose;
      return label_start(env) ? LLabel : LHash;
    case '|':
      if (char1(env, ')')) return LTexpCloser;
      return char1(env, ']') ? LQuoteClose : LBar;
    case '!':
      return lex_prefix(env, LBang);
    case '~':
      return lex_prefix(env, LTilde);
    case '@':
      return lex_prefix(env, LAt);
    case '%':
      return lex_prefix(env, LPercent);
    case '$':
      return lex_splice(peek1(env));
    case '.':
      if (identifier_start_char(peek1(env))) return LDotId;
      else if (opening_token(env, 1) && !is_id_char(peek1(env))) return LDotOpen;
      else return LSymop;
    case 0x2192: // →
      return LArrow;
    case 0x22b8: // ⊸
      return LLArrow;
    case 0x21d2: // ⇒
      return LCArrow;
    case '=':
      return LEquals;
    case 0x27e7: // ⟧
    case 0x2988: // ⦈
      return LTexpCloser;
    case '*':
    case '-':
      return LSymopSpecial;
    case '\\':
    case 0x2190: // ←
    case 0x2200: // ∀
    case 0x2237: // ∷
    case 0x2605: // ★
    case 0x27e6: // ⟦
    case 0x2919: // ⤙
    case 0x291a: // ⤚
    case 0x291b: // ⤛
    case 0x291c: // ⤜
    case 0x2987: // ⦇
      return LNothing;
  }
  return LSymop;
}


static Lexed lex_double_symop(Env *env, int32_t c1) {
  if (seq(env, "->")) return LArrow;
  if (seq(env, "=>")) return LCArrow;
  int32_t c2 = unsafe_peek(env, 1);
  switch (c1) {
    case '$':
      return c2 == '$' ? lex_splice(peek2(env)) : LSymop;
    case '|':
      return c2 == '|' && char2(env, ']') ? LQuoteClose : LSymop;
    case '.':
      return c2 == '.' ? LDotDot : LDotSymop;
    case '#':
      return LSymop;
    default:
      return valid_symop_two_chars(c1, c2) ? LSymop : LNothing;
  }
}


static bool before_closing_paren(TSLexer *lexer);

/**
 * Whether the operator that ends at `start` is that of a left section, which a closing parenthesis follows.
 *
 * > f = (1 - 2 +)
 *
 * When lookahead is `+`, the parser must decide whether to reduce `1 - 2` to `infix` because it is the operand of a
 * section, or to shift into another `infix`.
 * With a single lookahead token, this is not decidable, so the operators of sections have separate tokens.
 *
 * Note: The obvious solution would be to make `infix` left-associative, so it would always reduce.
 * Unfortunately, this doesn't work for minus, due to apparently unsurmountable problems caused by the
 * apply/infix/negation conflict.
 *
 * The caller must mark the end of its symbol before, and must not scan further text after this.
 */
static bool closes_section(Env *env, uint32_t start) {
  if (current_context(env) != TExp) return false;
  advance_before(env, start);
  return before_closing_paren(env->lexer);
}

/**
 * For the operators of left sections that the grammar lexes, this emits a zero-width token.
 */
static Symbol left_section_op(Env *env, uint32_t start) {
  return valid(env, LEFT_SECTION_OP) && closes_section(env, start) ? finish(LEFT_SECTION_OP, "left section") : FAIL;
}

static bool is_ticked_char(int32_t c) { return is_id_char(c) || c == '.' || c == '#'; }

/**
 * Specialization of `left_section_op` for ticked infix identifiers.
 *
 * Note: This will fail if there are extras between the ticks and the varid.
 */
static Symbol left_section_ticked(Env *env) {
  if (valid(env, LEFT_SECTION_OP)) {
    uint32_t end_tick = advance_while(env, 1, is_whitespace_char);
    end_tick = advance_while(env, end_tick, is_ticked_char);
    end_tick = advance_while(env, end_tick, is_whitespace_char);
    if (char_at(env, end_tick, '`')) return left_section_op(env, end_tick + 1);
  }
  return FAIL;
}

/**
 * This calls `symop_lookahead` to ensure that the position has advanced beyond the end of the symop, which is necessary
 * because newline lookahead may have validated the symop in a previous run.
 * This marks the range to emit a terminal.
 */
static Symbol finish_symop(Env *env, Symbol s) {
  Symbol section = s == CONSYM ? SECTION_CONSYM : SECTION_VARSYM;
  if (!valid(env, s) && !valid(env, section)) return FAIL;
  uint32_t after_symop = symop_lookahead(env);
  MARK("symop");
  if (valid(env, section) && closes_section(env, after_symop)) return section;
  return valid(env, s) ? s : FAIL;
}

/**
 * Tight ops like `dot.syntax` require that no initial whitespace was skipped.
 */
static Symbol tight_op(Env *env, bool whitespace, Symbol s) {
  if (!whitespace) return finish_if_valid(env, s, "tight_op");
  else return FAIL;
}

/**
 * Used for situations where the operator is followed by an opening token, and so can be a prefix op if it is preceded
 * by whitespace; but is no valid tight op and therefore becomes a regular operator if not preceded by whitespace or the
 * symbol is not valid.
 * Without whitespace, it is a prefix op only where no operator is valid, like `%` in `let{%1 x = y}`, since the
 * scanner cannot see the preceding character that GHC uses to tell `{%1` from `a%1`.
 *
 * Used for `%` (modifier) and for `.` followed by an opening token.
 */
static Symbol prefix_or_varsym(Env *env, bool whitespace, Symbol s) {
  if (whitespace || !valid(env, VARSYM)) SEQ(finish_if_valid(env, s, "prefix_or_varsym"));
  return finish_symop(env, VARSYM);
}

/**
 * Used for situations where the operator is followed by an opening token, and so can be a tight op if it is not
 * preceded by whitespace; but is no valid prefix op and therefore becomes a regular operator if preceded by whitespace
 * or the symbol is not valid.
 *
 * Only used for `.`, when a projection selector `(.fieldname)` is not valid at this position, so the dot becomes the
 * composition operator.
 */
static Symbol tight_or_varsym(Env *env, bool whitespace, Symbol s) {
  SEQ(tight_op(env, whitespace, s));
  return finish_symop(env, VARSYM);
}

/**
 * Used for situations where the operator is followed by an opening token, and so can be a tight op if it is not
 * preceded by whitespace or a prefix op if it is.
 *
 * If neither of those symbols is valid, fall back to a regular operator.
 *
 * Used for `!`, `~` and `@`.
 */
static Symbol infix_or_varsym(Env *env, bool whitespace, Symbol prefix, Symbol tight) {
  SEQ(finish_if_valid(env, whitespace ? prefix : tight, "infix_or_varsym"));
  return finish_symop(env, VARSYM);
}

static Symbol qualified_op(Env *env) {
  if (qualified_name(env, is_symop) == QualifiedTarget) {
    SEQ(left_section_op(env, symop_lookahead(env)));
    return QUALIFIED_OP;
  }
  return FAIL;
}

// --------------------------------------------------------------------------------------------------------
// Token lookahead
// --------------------------------------------------------------------------------------------------------

/**
 * Detect the start of a quasiquote: An opening bracket followed by an optional, possibly qualified varid and a vertical
 * bar, all without whitespace in between.
 * A list like `['|', '/']` or `[1|x]` has no such name.
 */
static bool is_qq_start(Env *env) {
  uint32_t i = 1;
  if (char_at(env, i, '|')) return true;
  while (is_conid_start_char(peek(env, i))) {
    i = advance_while(env, i, is_id_char);
    if (!char_at(env, i, '.')) return false;
    i++;
  }
  return varid_start_char(peek(env, i)) && char_at(env, advance_while(env, i, is_id_char), '|');
}

/**
 * An end token is a keyword like `else` or `deriving` that can end a layout without newline or indent.
 */
static Lexed try_end_token(Env *env, const char * restrict target, Lexed match) {
  if (token(env, target)) return match;
  else return LNothing;
}

#ifndef GHC2021_LEXICAL

static uint32_t indented_space_end(Env *env, uint32_t i);
static uint32_t proc_pattern_end(Env *env, uint32_t i);
static uint32_t proc_group_end(Env *env, uint32_t j);
static bool rec_block_binds(Env *env, uint32_t start);
static bool only_field_names(Env *env, uint32_t i);

/**
 * GHC reserves `proc` only with Arrows, while this grammar parses modules with and without that extension, such as
 * pandoc's arrow readers beside its calls of `System.Process.proc`.
 * So the scanner lexes `proc` as the keyword only when a single pattern and `->` follow it, as in
 * `proc (a, b) -> f -< a`; elsewhere, as in `proc <- spawn`, it is a variable.
 * The end is marked after the keyword before the lookahead, so the token spans only the keyword.
 */
static Symbol proc_keyword(Env *env) {
  MARK("proc");
  uint32_t start = indented_space_end(env, 4);
  // Only a bracket may follow without whitespace, as in `proc() -> f -< ()`; `proc.f` and `proc!i` are variables.
  if (start == 0 || (start == 4 && !char_at(env, 4, '(') && !char_at(env, 4, '['))) return FAIL;
  uint32_t end = proc_pattern_end(env, start);
  if (end == 0) return FAIL;
  uint32_t arrow = indented_space_end(env, end);
  if (arrow == 0) return FAIL;
  uint32_t after = arrow;
  if (char_at(env, arrow, 0x2192)) after = arrow + 1;
  else if (char_at(env, arrow, '-') && char_at(env, arrow + 1, '>')) after = arrow + 2;
  return after > arrow && !symop_char(peek(env, after)) ? PROC : FAIL;
}

/**
 * Skip whitespace from `i`, returning the index after it, or 0 at a line indented no deeper than the current layout,
 * where layout ends the construct that the keyword would start.
 */
static uint32_t indented_space_end(Env *env, uint32_t i) {
  bool newline = false;
  uint32_t indent = 0;
  for (;; i++) {
    int32_t c = peek(env, i);
    if (is_newline(c)) {
      newline = true;
      indent = 0;
    }
    else if (c == '\t') indent += 8 - indent % 8;
    else if (is_space_char(c)) indent++;
    else return newline && indent <= current_indent(env) ? 0 : i;
  }
}

/**
 * The end of the single pattern atom at `i`, including bracketed groups and a record's field braces, or 0 if none
 * ends before the end of the expression.
 */
static uint32_t proc_pattern_end(Env *env, uint32_t i) {
  for (uint32_t j = i;;) {
    uint32_t start = j;
    while (j != 0) {
      int32_t c = peek(env, j);
      if (c == '(' || c == '[' || c == '{') j = proc_group_end(env, j);
      else if (is_id_char(c) || c == '.' || c == '@' || c == '~' || c == '!') j++;
      else break;
    }
    if (j <= start) return 0;
    uint32_t next = indented_space_end(env, j);
    if (next <= j || !char_at(env, next, '{')) return j;
    j = next;
  }
}

/**
 * The index after the bracketed group opening at `j`, or 0 if a line ends the expression first.
 */
static uint32_t proc_group_end(Env *env, uint32_t j) {
  uint32_t depth = 0;
  do {
    int32_t c = peek(env, j);
    if (c == 0) return 0;
    if (is_newline(c)) {
      j = indented_space_end(env, j);
      if (j == 0) return 0;
      continue;
    }
    if (c == '(' || c == '[' || c == '{') depth++;
    else if (c == ')' || c == ']' || c == '}') depth--;
    j++;
  }
  while (depth > 0);
  return j;
}

/**
 * `rec` is the keyword only before a statement block. On the line of its `rec`, a block looks like the arguments of a
 * function with that name, as in `rec 0 args`, so there it must bind something.
 */
static Symbol rec_keyword(Env *env) {
  MARK("rec");
  uint32_t line = advance_while(env, 3, is_space_char_or_tab);
  uint32_t next = indented_space_end(env, line);
  int32_t c = peek(env, next);
  if (next == 0 || (next == 3 && c != '{')) return FAIL;
  switch (c) {
    case 0:
    case ')':
    case ']':
    case '}':
    case ',':
    case ';':
    case '`':
      return FAIL;
    case '{':
      return REC;
    case '!':
    case '~':
      if (!opening_token(env, next + 1)) return FAIL;
      break;
    case '-':
      return char_at(env, next + 1, '-') ? REC : FAIL;
    default:
      if (symop_char(c)) return FAIL;
  }
  return next > line || rec_block_binds(env, next) ? REC : FAIL;
}

/**
 * Whether a statement of the block that would start at `start`, on the line of its `rec`, is a binding. A `<-` in
 * brackets or after a `do` belongs to another construct. The limit keeps the time linear for nested calls on one line.
 */
static bool rec_block_binds(Env *env, uint32_t start) {
  const uint32_t limit = start + 1024;
  const uint32_t advanced = env->state->lookahead.size - env->state->lookahead.offset - start;
  const uint32_t column = env->lexer->get_display_column(env->lexer, 8) - advanced;
  uint32_t depth = 0;
  bool first = true;
  bool nested = false;
  for (uint32_t i = start; i < limit;) {
    int32_t c = peek(env, i);
    if (c == 0) return false;
    if (is_newline(c)) {
      uint32_t indent = 0;
      for (i++; is_space_char_or_tab(peek(env, i)); i++) indent += peek(env, i) == '\t' ? 8 - indent % 8 : 1;
      if (is_newline(peek(env, i))) continue;
      if (indent < column) return false;
      if (indent == column && depth == 0) {
        first = true;
        nested = false;
      }
      continue;
    }
    if (first && token_from(env, "let", i)) return true;
    first = false;
    if (is_id_char(c)) {
      if (depth == 0 && (token_from(env, "do", i) || token_from(env, "mdo", i))) nested = true;
      i = advance_while(env, i, is_id_char);
    }
    else if (symop_char(c)) {
      uint32_t end = advance_while(env, i, symop_char);
      bool arrow = c == 0x2190 ? end == i + 1 : c == '<' && end == i + 2 && char_at(env, i + 1, '-');
      if (arrow && depth == 0 && !nested) return true;
      i = end;
    }
    else {
      if (c == '(' || c == '[' || c == '{') depth++;
      else if (c == ')' || c == ']' || c == '}') {
        if (depth == 0) return false;
        depth--;
      }
      else if (c == ';' && depth == 0) return false;
      else if (c == '"') {
        for (i++; !char_at(env, i, '"'); i++) {
          if (char_at(env, i, '\\')) i++;
          if (peek(env, i) == 0 || is_newline(peek(env, i))) return false;
        }
      }
      i++;
    }
  }
  return false;
}

/**
 * `pattern` is the keyword only before the head of a pattern synonym: a constructor with variables or field names, or
 * an infix constructor like `x :> y`. Elsewhere, as in `pattern :: Text` or `pattern (a, b) = a`, it is a variable.
 */
static Symbol pattern_keyword(Env *env) {
  MARK("pattern");
  uint32_t next = indented_space_end(env, 7);
  if (next == 0) return FAIL;
  int32_t c = peek(env, next);
  if (c == '(') return char_at(env, advance_while(env, next + 1, is_space_char_or_tab), ':') ? PATTERN : FAIL;
  if (next == 7) return FAIL;
  bool constructor = is_conid_start_char(c);
  if (!constructor && !varid_start_char(c)) return FAIL;
  uint32_t after = indented_space_end(env, advance_while(env, next, is_id_char));
  if (constructor) return after != 0 && char_at(env, after, '{') && !only_field_names(env, after + 1) ? FAIL : PATTERN;
  if (after == 0) return FAIL;
  int32_t operand = peek(env, after + 1);
  if (char_at(env, after, ':')) return operand != ':' || symop_char(peek(env, after + 2)) ? PATTERN : FAIL;
  return char_at(env, after, '`') && is_conid_start_char(operand) ? PATTERN : FAIL;
}

/**
 * Whether the braces before `i` can belong to a record pattern synonym, whose head has names only. A record pattern,
 * as in `pattern Regex{..} = reRe` or `pattern Regex{reRe = x} = x`, is the argument of a function.
 */
static bool only_field_names(Env *env, uint32_t i) {
  const uint32_t start = i;
  for (;; i++) {
    int32_t c = peek(env, i);
    if (is_id_char(c) || is_space_char_or_tab(c) || is_newline(c) || c == ',') continue;
    return c != '=' && c != '.' && (c != '}' || i > start);
  }
}

#endif

/**
 * Check that a symop consists only of minuses after the second character.
 */
static bool only_minus(Env *env) {
  uint32_t i = 2;
  while (peek(env, i) == '-') i++;
  return !symop_char(peek(env, i));
}

/**
 * Check that a symop consists only of minuses, making it a comment herald.
 */
static bool line_comment_herald(Env *env) {
  return seq(env, "--") && only_minus(env);
}

static Lexed lex_cpp(Env *env) {
  switch(cpp_directive(env)) {
    case CppElse:
      return LCppElse;
    case CppNothing:
      return LNothing;
    default:
      return LCpp;
  }
}

/**
 * Lex pragmas, comments and CPP.
 */
static Lexed lex_extras(Env *env, bool allow_cpp) {
  switch (peek0(env)) {
    case '{':
      if (char1(env, '-')) return char2(env, '#') ? LPragma : LBlockComment;
      break;
    case '#':
#ifdef HSC_EXT
      // The token of a skipped `##else` branch ends right before its `##endif`, so no newline announces that one.
      if (allow_cpp || env->lexer->get_display_column(env->lexer, 8) == 0 || !char1(env, '#')) return lex_cpp(env);
#else
      if (allow_cpp) return lex_cpp(env);
#endif
      break;
    case '-':
      if (line_comment_herald(env)) return LLineComment;
      break;
    default:
      break;
  }
  return LNothing;
}

static Lexed dialect_symop(Lexed token, bool qualifying);

/**
 * The main lexing entry point, branching on the first character, then advancing as far as necessary to identify all
 * interesting tokens.
 */
// code-gauge-allow functionNcss -- The lexer dispatches on the leading character before contextual interpretation.
static Lexed lex(Env *env, bool bol) {
  SEQ(lex_extras(env, bol));
  if (symop_char(peek0(env))) return dialect_symop(lex_symop(env), true);
  switch (peek0(env)) {
    case 'w':
      return try_end_token(env, "where", LWhere);
    case 'i':
      return try_end_token(env, "in", LIn);
    case 't':
      return try_end_token(env, "then", LThen);
    case 'e':
      return try_end_token(env, "else", LElse);
    case 'o':
      return try_end_token(env, "of", LOf);
    case 'd':
      return try_end_token(env, "deriving", LDeriving);
    case 'm':
      if ((uninitialized(env) || in_module_header(env)) && token(env, "module")) return LModule;
      break;
    case '{':
      return LBraceOpen;
    case '}':
      return LBraceClose;
    case ';':
      return LSemi;
    case '`':
      return LTick;
    case '[':
      if (valid(env, QQ_START) && is_qq_start(env)) return LBracketOpen;
      break;
    case ']':
    case ')':
    case ',':
      return LTexpCloser;
    default:
      if (is_conid_start_char(peek0(env))) return LUpper;
      break;
  }
  return LNothing;
}

// --------------------------------------------------------------------------------------------------------
// CPP
// --------------------------------------------------------------------------------------------------------

#ifdef HSC_EXT
static void hsc_skip_cpp_else(Env *env, bool emit);
#endif

static Symbol cpp_else(Env *env, bool emit) {
#ifdef HSC_EXT
  hsc_skip_cpp_else(env, emit);
  return emit ? finish(CPP, "hsc cpp-else") : FAIL;
#else
  uint32_t nesting = 1;
  do {
    take_line_escaped_newline(env);
    if (emit) MARK("cpp_else");
    S_ADVANCE;
    reset_lookahead(env);
    switch (cpp_directive(env)) {
      case CppStart:
        nesting++;
        break;
      case CppEnd:
        nesting--;
        break;
      default:
        break;
    }
  }
  while (not_eof(env) && nesting > 0);
  if (emit) return finish(CPP, "cpp-else");
  else return FAIL;
#endif
}

static void take_cpp_line(Env *env);

static Symbol cpp_line(Env *env) {
  take_cpp_line(env);
  return finish_marked(env, CPP, "cpp");
}

static void take_cpp_line(Env *env) {
#ifdef HSC_EXT
  hsc_take_cpp(env);
#else
  take_line_escaped_newline(env);
#endif
}

// --------------------------------------------------------------------------------------------------------
// Comments
// --------------------------------------------------------------------------------------------------------

static bool comment_haddock(Env *env, uint32_t i, bool block) {
  if (peek(env, i) == ' ' && peek(env, i + 1) == '$') return true;
  if (block && peek(env, i) == '$') return true;
  while (not_eof(env)) {
    int32_t c = peek(env, i++);
    if (c == '|' || c == '^') return true;
    if (!is_space_char_or_tab(c)) break;
  }
  return false;
}

static bool continues_line_comment(Env *env, bool haddock) {
  if (haddock) return seq(env, "--") && peek(env, 2) != '-' && !seq(env, "-- $");
  return line_comment_herald(env) && (peek(env, 2) == '-' || !comment_haddock(env, 2, false));
}

static bool haddock_indent(int32_t c) {
  return is_space_char_or_tab(c) || c == '\v' || c == '\f' || c == '\r';
}

static void consume_comment_newline(Env *env) {
  int32_t end = PEEK;
  S_ADVANCE;
  if (end == '\r' && PEEK == '\n') S_ADVANCE;
}

/**
 * Consecutive line comments form one node, except that a Haddock comment starts a new node.
 */
static Symbol line_comment(Env *env) {
  bool haddock = peek(env, 2) != '-' && comment_haddock(env, 2, false);
  do {
    take_line(env);
    MARK("inline comment");
    if (haddock) consume_comment_newline(env);
    else S_ADVANCE;
    reset_lookahead(env);
    if (haddock) {
      advance_while(env, 0, haddock_indent);
      reset_lookahead(env);
    }
  } while (continues_line_comment(env, haddock));
  return haddock ? HADDOCK : COMMENT;
}

// code-gauge-allow functionNcss -- The loop handles nested delimiters and column updates together.
static uint32_t consume_block_comment(Env *env, uint32_t col) {
  uint32_t level = 0;
  env->comment_closed = false;
  while (not_eof(env)) {
    col++;
    switch (PEEK) {
      case '{':
        S_ADVANCE;
        if (PEEK != '-') break;
        S_ADVANCE;
        col++;
        level++;
        break;
      case '-':
        S_ADVANCE;
        if (PEEK != '}') break;
        S_ADVANCE;
        col++;
        if (level == 0) {
          env->comment_closed = true;
          return col;
        }
        level--;
        break;
      NEWLINE_CASES:
        S_ADVANCE;
        col = 0;
        break;
      case '\t':
        S_ADVANCE;
        col += 7 - (col - 1) % 8;
        break;
      default:
        S_ADVANCE;
        break;
    }
  }
  return col;
}

static Symbol block_comment(Env *env) {
  Symbol sym = comment_haddock(env, 2, true) ? HADDOCK : COMMENT;
  consume_block_comment(env, 0);
  if (!env->comment_closed) return finish_marked(env, UNTERMINATED_COMMENT, "unterminated block_comment");
  return finish_marked(env, sym, "block_comment");
}

// --------------------------------------------------------------------------------------------------------
// Pragma
// --------------------------------------------------------------------------------------------------------

static bool consume_pragma(Env *env) {
  if (seq(env, "{-#")) {
    while (!seq(env, "#-}") && not_eof(env)) {
      reset_lookahead(env);
      advance_over(env, 0);
    }
    return true;
  }
  return false;
}

/**
 * Since pragmas can occur anywhere, like comments, but contrarily determine indentation when occurring at the beginning
 * of a line in layouts, this sets `NResume` to continue newline processing with the indent of the pragma.
 *
 * If the pragma is followed by newline, this only ensures that no semicolon is emitted (since this rule is run before
 * `semicolon` and `NResume` restarts lookahead).
 *
 * Otherwise it ensures that the following token is treated as a layout element with the correct indent.
 */
static Symbol pragma(Env *env) {
  if (consume_pragma(env)) {
    MARK("pragma");
    if (env->state->newline.state != NInactive) env->state->newline.state = NResume;
    return finish(PRAGMA, "newline");
  }
  return FAIL;
}

// --------------------------------------------------------------------------------------------------------
// Quasiquote
// --------------------------------------------------------------------------------------------------------

static Symbol qq_body(Env *env) {
  env->state->quoter = false;
  for (;;) {
    if (is_eof(env)) return finish(QQ_BODY, "qq_body");
    else if (PEEK == 0x27e7) {
      return finish_marked(env, QQ_BODY, "qq_body");
    }
    else if (PEEK == '|') {
      MARK("qq_body");
      S_ADVANCE;
      if (PEEK == ']') {
        return finish(QQ_BODY, "qq_body");
      }
    } else S_ADVANCE;
  }
}

// --------------------------------------------------------------------------------------------------------
// Semicolon
// --------------------------------------------------------------------------------------------------------

/**
 * When encountering explicit semicolons, we want to ensure that a subsequent newline doesn't trigger a layout
 * semicolon, so we set `skip_semi`.
 * If the next symbol is not a newline (and not another semicolon), the scanner will immediate end up in
 * `resolve_semicolon`, matching the condition, where we unset the flag to avoid a mid-line semicolon from influencing
 * an unrelated newline.
 *
 * Take this example:
 *
 * > a = 1;;
 * > b = 2
 * > ;;c = 3
 *
 * At the first semicolon, `explicit_semicolon` is called (conditioned on `LSemi` in `process_token_interior`) and
 * SEMICOLON is valid, so the flag is set.
 * The scanner will be called again immediately without advancing, and first enter `resolve_semicolon`, which does
 * nothing because the next token is still `LSemi`.
 * Next it will enter `explicit_semicolon` again.
 * SEMICOLON is valid, but since the flag is set we fall through and defer to internal lexing.
 * The grammar advances into `semi` (in `util.js`), which causes SEMICOLON to become invalid.
 * The scanner is executed before the second semicolon, where both functions skip again, this time additionally because
 * SEMICOLON is now invalid.
 *
 * In the next scan, the newline branch is taken in `scan`, so this function is not executed again.
 * Newline lookahead finds the next line to begin at column 0, which would usually trigger a layout semicolon in
 * `semicolon`, but that is inhibited by `skip_semi`, so the scan only skips whitespace and resets the newline state,
 * which unsets `skip_semi` again.
 * In the following scan, the conditions for both functions are unfulfilled, so parsing continues regularly until the
 * next newline.
 *
 * Newline lookahead now encounters the third semicolon on the next line and sets `no_semi`, which supersedes
 * `skip_semi` and prohibits layout semicolon irreversibly, so the explicit semicolons are parsed by the grammar.
 *
 * Now consider an inline semicolon:
 *
 * > f = let
 * >   a = 1; b = 2
 * >   c = 3; {- x -}
 * >   d = 4
 * >   in c
 *
 * When the semicolon is lexed, `explicit_semicolon` sets `skip_semi`.
 * If we would not reset it until the newline, no layout semicolon would be generated before `c`, resulting in a parse
 * error at `=`.
 * Therefore, `resolve_semicolon` unsets `skip_semi` when lexing `b`, triggered by `skip_semi` being set and the next
 * token not being `LSemi`.
 *
 * The semicolon after `c = 3` is followed by a comment, so it is unclear if there is going to be another layout element
 * in the same line.
 * If there is none, the situation is the same as in the first example's first line; if another layout element were to
 * follow, `skip_semi` would need to be reset like in this example's first line.
 * Therefore, `resolve_semicolon` also keeps the flag as it is in this case.
 */
static Symbol explicit_semicolon(Env *env) {
  if (valid(env, SEMICOLON) && !env->state->newline.skip_semi) {
    env->state->newline.skip_semi = true;
    set_clauses(env, 0);
    return update_state("explicit semicolon enable");
  }
  return FAIL;
}

static Symbol resolve_semicolon(Env *env, Lexed next) {
  if (env->state->newline.skip_semi) {
    switch(next) {
      case LLineComment:
      case LBlockComment:
      case LPragma:
      case LSemi:
        break;
      case LSymop:
      case LDotSymop:
      case LTick:
      case LHash:
      case LLArrow:
        SEQ(end_layout_infix(env));
        // fallthrough
      default:
        env->state->newline.skip_semi = false;
        return update_state("explicit semicolon disable");
    }
  }
  return FAIL;
}

static Symbol semicolon(Env *env) {
  if (pending_layout_semicolon(env)) {
    env->state->newline.no_semi = true;
    set_clauses(env, 0);
    return finish(SEMICOLON, "newline");
  }
  else return FAIL;
}

// --------------------------------------------------------------------------------------------------------
// High-level `Lexed` dispatch
// --------------------------------------------------------------------------------------------------------

/**
 * Process a `Lexed` token if it results in a layout end or an extra.
 *
 * This is called by `newline_post` before marking, so the actions must not fail after advancing.
 */
// code-gauge-allow functionNcss -- Each lexical token has its own layout-ending or extra-token action.
static Symbol process_token_safe(Env *env, Lexed next, bool allow_pragma) {
  switch (next) {
    case LWhere:
      return end_layout_where(env);
    case LIn:
      return end_layout_in(env);
    case LThen:
    case LElse:
    case LOf:
      return end_layout(env, "then/else/of");
    case LDeriving:
      return end_layout_deriving(env);
    case LBar:
      return end_layout_bar(env);
    case LPragma:
      return allow_pragma ? pragma(env) : FAIL;
    case LBlockComment:
      return block_comment(env);
    case LLineComment:
      return line_comment(env);
    case LCppElse:
      return cpp_else(env, true);
    case LCpp:
      return cpp_line(env);
    case LSymop:
    case LDotSymop:
    case LTick:
    case LHash:
    case LQualifiedOp:
    case LAnnotation:
    case LLArrow:
      return end_layout_infix(env);
    case LUnboxedClose:
      SEQ(token_end_layout_texp(env));
      return end_layout_infix(env);
    case LArrow:
      if (!valid(env, ARROW)) return token_end_layout_texp(env);
      if (valid(env, MINUS) && layout_in_guard(env) && !(current_item(env).clauses & (LambdaArrow | Annotation))) return end_layout(env, "guard arrow");
      break;
    case LEquals:
      return end_layout_equals(env);
    case LTexpCloser:
      return token_end_layout_texp(env);
    case LQuoteClose:
      return end_layout_quote(env);
    default:
      break;
  }
  return FAIL;
}

/**
 * After the zero-width qualifying dot of `(.`, the dot is the operator of a right section like `(.f x)` unless the
 * dotted field names that follow close the parentheses, as in the projection selector `(.a.b)`.
 * Failing leaves the dot to the grammar's selector literal; the end is marked first so a section's operator spans only
 * the dot despite the lookahead.
 */
static Symbol section_dot(Env *env) {
  if (!valid(env, VARSYM)) return FAIL;
  uint32_t i = symop_lookahead(env);
  MARK("section_dot");
  i = advance_while(env, i, is_id_char);
  while (char_at(env, i, '.') && varid_start_char(peek(env, i + 1))) i = advance_while(env, i + 1, is_id_char);
  i = advance_while(env, i, is_whitespace_char);
  return char_at(env, i, ')') ? FAIL : VARSYM;
}

static Symbol dot_id(Env *env, bool whitespace) {
  // A projection names a field, which is a varid, so a dot before a conid only qualifies or composes.
  if (!varid_start_char(peek1(env))) return tight_or_varsym(env, whitespace, QUAL_DOT);
  SEQ(finish_if_valid(env, whitespace ? PREFIX_DOT : TIGHT_DOT, "symop"));
  SEQ(tight_op(env, whitespace, QUAL_DOT));
  return whitespace ? FAIL : section_dot(env);
}

/**
 * A star is a type as well, so this token is valid wherever a star is.
 */
static Symbol closing_star(Env *env) {
  if (!valid(env, CLOSING_STAR)) return FAIL;
  uint32_t end = symop_lookahead(env);
  MARK("closing star");
  return closes_section(env, end) ? finish(CLOSING_STAR, "closing star") : FAIL;
}

/**
 * `*` and `-`, which the grammar lexes.
 */
static Symbol special_symop(Env *env) {
  if (char0(env, '*')) return closing_star(env);
  SEQ(left_section_op(env, symop_lookahead(env)));
  return finish_if_valid(env, MINUS, "symop");
}

/**
 * Process a `Lexed` token if it results in a symbolic operator.
 */
// code-gauge-allow functionNcss -- The dispatch keeps operator classification and lexical dialect alternatives together.
static Symbol process_token_symop(Env *env, bool whitespace, Lexed next) {
  next = dialect_symop(next, !whitespace && valid(env, QUAL_DOT));
#ifdef HSC_EXT
  if (next == LHscHash) return finish_if_valid(env, HSC_HASH, "hsc hash");
#endif
  switch (next) {
    case LDotDot:
      if (current_context(env) == Bracket) SEQ(finish_if_valid(env, DOTDOT, "symop"));
      return tight_op(env, whitespace, QUAL_DOT);
    case LDotId:
      return dot_id(env, whitespace);
    case LDotSymop:
      return tight_or_varsym(env, whitespace, QUAL_DOT);
    case LDotOpen:
      return prefix_or_varsym(env, whitespace, PREFIX_DOT);
    case LBang:
      return infix_or_varsym(env, whitespace, PREFIX_BANG, TIGHT_BANG);
    case LTilde:
      return infix_or_varsym(env, whitespace, PREFIX_TILDE, TIGHT_TILDE);
    case LAt:
      return infix_or_varsym(env, whitespace, PREFIX_AT, TIGHT_AT);
    case LPercent:
      return prefix_or_varsym(env, whitespace, PREFIX_PERCENT);
    case LSymop:
      return finish_symop(env, char0(env, ':') ? CONSYM : VARSYM);
    // The following are handled here despite not being purely symop tokens because `process_token_symop` is executed
    // last, and these handlers all have potentially quite far lookahead and can fail.
    case LSymopSpecial:
      return special_symop(env);
    // An operator outside types, which the grammar decides.
    case LLArrow:
      return left_section_op(env, symop_lookahead(env));
    case LUnboxedClose:
      if (valid(env, UNBOXED_END) && current_context(env) == Unboxed) return unboxed_end(env);
      return finish_symop(env, VARSYM);
    case LHash:
      return finish_symop(env, VARSYM);
    case LTick:
      return left_section_ticked(env);
    case LUpper:
      if (valid(env, QUALIFIED_OP) || valid(env, LEFT_SECTION_OP)) SEQ(qualified_op(env));
      break;
    default:
      break;
  }
  return FAIL;
}

static bool starts_block_expression(Env *env, uint32_t start) {
  return token_from(env, "do", start) || token_from(env, "case", start) || token_from(env, "if", start) ||
         token_from(env, "let", start);
}

static Symbol process_token_splice(Env *env, Lexed next) {
  switch (next) {
    case LDollar:
      if (!valid(env, SPLICE)) return finish_symop(env, VARSYM);
      // `f $do` applies an operator.
      if (valid(env, VARSYM) && starts_block_expression(env, symop_lookahead(env))) {
        env->state->pending = PendingDollar;
        return update_state("tight dollar");
      }
      return finish(SPLICE, "symop");
    default:
      break;
  }
  return FAIL;
}

/**
 * End the layouts within the head of a conditional or `case`, then the head itself.
 */
static Symbol end_head(Env *env, Symbol keyword) {
  SEQ(end_layout(env, "else/of"));
  if (!valid(env, keyword) || current_context(env) != Guard) return FAIL;
  pop(env);
  MARK("end head");
  return finish(keyword, "end head");
}

/**
 * Process a `Lexed` token for an interior position.
 */
static Symbol process_token_interior(Env *env, Lexed next) {
  switch (next) {
    case LBraceClose:
#ifdef HSC_EXT
      if (current_context(env) == HscBraces) return FAIL;
#endif
      SEQ(end_layout_brace(env));
      return token_end_layout_texp(env);
    // Skip layout start
    case LModule:
      return FAIL;
    case LSemi:
      return explicit_semicolon(env);
    case LElse:
      return end_head(env, ELSE);
    case LOf:
      return end_head(env, OF);
    case LBracketOpen:
      env->state->quoter = true;
      return finish(QQ_START, "qq_start");
    default:
      break;
  }
  SEQ(process_token_safe(env, next, true));
  return start_layout_interior(env, next);
}

/**
 * Process a `Lexed` token to initialize the context stack.
 */
static Symbol process_token_init(Env *env, uint32_t indent, Lexed next) {
  env->state->initialized = true;
  switch (next) {
    case LModule:
      push_context(env, ModuleHeader, 0);
      return update_state("init");
    case LBraceOpen:
      advance_over(env, 0);
      MARK("init brace");
      push_context(env, Braces, indent);
      return finish(START_EXPLICIT, "init");
    default:
      push_context(env, DeclLayout, indent);
      return finish(START, "init");
  }
}

// --------------------------------------------------------------------------------------------------------
// Newline actions
// --------------------------------------------------------------------------------------------------------

/**
 * `NoSpace` + `newline_init()` means that we're at the very beginning of the file, where we start in `NResume` mode
 * without a newline character that can tell us where we are.
 */
static Symbol newline_extras(Env *env, Space space) {
  bool bol = space == BOL || (space == NoSpace && newline_init(env));
  Lexed next = lex_extras(env, bol);
  dbg("newline extras token: %s\n", token_names[next]);
  return process_token_safe(env, next, true);
}

/**
 * Whether an operator is valid only in a left section, which its end has to be marked for before the lookahead can tell.
 * If there is none, the run must not succeed with the update symbol, which would then include the operator.
 */
static bool needs_section_lookahead(Env *env) {
  return (valid(env, CLOSING_STAR) && PEEK == '*') || (valid(env, SECTION_VARSYM) && !valid(env, VARSYM))
    || (valid(env, SECTION_CONSYM) && !valid(env, CONSYM));
}

// Don't finish newline processing before pragmas – they are indicators of layout indent, but since they are extras,
// they cannot consume a semicolon, so when there's a pragma on a line of its own, we would get two semicolons if we
// finished here.
// It's guaranteed that the newline state was committed at least once because `newline_lookahead` sets `unsafe` when
// finding a pragma.
static Symbol newline_process(Env *env) {
  dbg("newline post\n");
  Lexed end = env->state->newline.end;
  const bool explicit_start = end == LBraceOpen && valid_layout_start_sym(env) != FAIL;
  if (!explicit_start) SEQ(end_layout_indent(env));
  SEQ(process_token_safe(env, end, false));
  Space space = skip_whitespace(env);
  MARK("newline_post");
  if (env->state->newline.unsafe) SEQ(newline_extras(env, space));
  if (!env->state->newline.eof) SEQ(start_layout_newline(env));
  // TODO it is only necessary to run this late because of very few situations, like nondecreasing indent.
  // But it has the consequence that whitespace is included in the parent in nested layouts.
  // Maybe there's a way to run it before and after `start_layout_newline` with conditions.
  Symbol item = explicit_start ? FAIL : semicolon(env);
  // `newline_extras` has ruled out that a comment comes before the token, and the scanner has nothing to do there.
  if (item == FAIL || end == LNothing || end == LUpper) reset_newline(env);
  if (item != FAIL) return item;
  if (uninitialized(env)) SEQ(process_token_init(env, start_column(env), end));
  else if (!needs_section_lookahead(env)) {
    SEQ(process_token_symop(env, true, end));
    SEQ(process_token_splice(env, end));
  }
  return update_state("newline final");
}

static Symbol newline_post(Env *env) {
  Symbol res = newline_process(env);
  if (newline_init(env)) env->state->newline.state = NProcess;
  return res;
}

static void skip_layout_comment(Env *env, bool haddock) {
  take_line(env);
  if (haddock && not_eof(env)) consume_comment_newline(env);
}

static Lexed lex_after_comment(Env *env, bool beginning_of_line, bool *after_haddock) {
  if (*after_haddock && continues_line_comment(env, true)) return LLineComment;
  Lexed end = lex(env, beginning_of_line);
  *after_haddock = end == LLineComment && peek(env, 2) != '-' && comment_haddock(env, 2, false);
  return end;
}

/**
 * Repeatedly lex lookahead until encountering something that is neither a comment nor CPP, skipping whitespace and
 * newlines in between.
 */
// code-gauge-allow functionNcss -- Newline lookahead retains shared layout state across token alternatives.
static void newline_lookahead(Env *env, Newline *newline) {
  bool after_haddock = false;
  for (;;) {
    // Using `peek0` to look for whitespace requires the lookahead buffer to have been reset immediately before this
    // statement – so before the call to this function or at the end of the for loop body.
    // The reason this isn't using `lexer->lookahead` is that the function may be called at an interior position, to
    // skip extras.
    switch (peek0(env)) {
      NEWLINE_CASES:
        if (peek0(env) == '\n') after_haddock = false;
        skip_over(env, 0);
        newline->indent = 0;
        break;
      case '\t':
        skip_over(env, 0);
        newline->indent += 8 - newline->indent % 8;
        break;
      default:
        if (is_space_char(peek0(env)) || (after_haddock && peek0(env) == '\v')) {
          skip_over(env, 0);
          newline->indent++;
          break;
        }
        newline->end = lex_after_comment(env, newline->indent == 0, &after_haddock);
        dbg("newline token: %s\n", token_names[newline->end]);
        // Newlines without extras are only safe if `lex` didn't advance the lexer over non-whitespace.
        newline->unsafe |= !no_lookahead(env);
        switch (newline->end) {
          case LEof:
            newline->indent = 0;
            newline->eof = true;
            return;
          // If/then blocks can have semicolons, but don't have a layout.
          // Allowing layout semicolons costs 100kB.
          case LThen:
          case LElse:
          case LSemi:
            newline->no_semi = true;
            return;
          case LBlockComment:
            newline->indent = consume_block_comment(env, newline->indent + 2);
            break;
          case LLineComment:
            newline->indent = 0;
            skip_layout_comment(env, after_haddock);
            break;
          case LCppElse:
            cpp_else(env, false);
            take_cpp_line(env);
            break;
          case LCpp:
            take_cpp_line(env);
            break;
          default:
            return;
        }
    }
    reset_lookahead(env);
  }
}

/**
 * Perform newline lookahead, then either finish the run if the position was advanced into the next token, or directly
 * start newline processing if not.
 */
static Symbol newline_start(Env *env) {
  dbg("newline lookahead\n");
  env->state->newline.state = NInit;
  newline_lookahead(env, &env->state->newline);
  if (is_semicolon_context(env) && indent_lesseq(env, env->state->newline.indent)) {
    if (env->state->newline.end == LUpper) {
      if (qualified_name(env, is_symop) == QualifiedTarget) env->state->newline.end = LQualifiedOp;
      env->state->newline.unsafe = true;
    }
    else if (env->state->newline.end == LNothing && seq(env, "::") && !symop_char(peek2(env))) {
      env->state->newline.end = LAnnotation;
      env->state->newline.unsafe = true;
    }
  }
  if (env->state->newline.unsafe) return update_state("newline lookahead");
  else return newline_post(env);
}

/**
 * Whether a token that starts with `c` neither ends a layout nor is a comment, which excludes the first letters of the
 * keywords in `lex`.
 */
static bool is_plain_item_start(int32_t c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z' && !strchr("deimotw", c)) || c == '_' || c == '(' || c == '"';
}

static Symbol interior(Env *env, bool whitespace);
static bool constraint_lookahead_valid(Env *env);

/**
 * Whether the scanner has nothing to do at the next token of a line, so that the lexer can skip the whitespace.
 */
static bool is_plain_continuation(Env *env) {
  if (is_eof(env) || constraint_lookahead_valid(env) || layout_in_guard(env)) return false;
#ifndef GHC2021_LEXICAL
  if ((PEEK == 'p' && (valid(env, PROC) || valid(env, PATTERN))) || (PEEK == 'r' && valid(env, REC))) return false;
#endif
  if (valid(env, SIZED_INTEGER) && PEEK >= '0' && PEEK <= '9') return false;
  return lex(env, true) == LNothing;
}

static void skip_indent(Env *env) {
  Newline *newline = &env->state->newline;
  while (true) {
    if (PEEK == '\n' || PEEK == '\r') newline->indent = 0;
    else if (PEEK == ' ') newline->indent++;
    else if (PEEK == '\t') newline->indent += 8 - newline->indent % 8;
    else break;
    S_SKIP;
  }
}

/**
 * Most newlines need at most a semicolon, so this decides those in a single run, instead of one for the lookahead, one
 * for the semicolon, and one to finish the newline.
 */
static Symbol newline_first(Env *env) {
  Newline *newline = &env->state->newline;
  if (newline->skip_semi) return newline_start(env);
  skip_indent(env);
  // The lexer cannot skip a form feed, and what comes after it or a space beyond ASCII still belongs to the newline.
  if (PEEK == '\f' || is_space_char(PEEK)) return newline_start(env);
  if (after_error(env) || uninitialized(env) || indent_less(env, newline->indent)
      || valid_layout_start_sym(env) != FAIL || valid(env, START_CONDITION)) return newline_start(env);
  // This can be a qualified operator.
  if (PEEK >= 'A' && PEEK <= 'Z' && (valid(env, QUALIFIED_OP) || valid(env, LEFT_SECTION_OP))) return newline_start(env);
  if (is_plain_item_start(PEEK)) {
    MARK("newline item");
    Symbol result = semicolon(env);
    reset_newline(env);
    return result == FAIL ? interior(env, true) : result;
  }
  if (pending_layout_semicolon(env) || !is_plain_continuation(env)) return newline_start(env);
  reset_newline(env);
  return FAIL;
}

/**
 * Perform newline lookahead with preset indent, used at the beginning of a file and after pragmas.
 */
static Symbol newline_resume(Env *env) {
  dbg("newline resume\n");
  Newline previous = env->state->newline;
  // Skip space between the pragma end and the next token, which might be the first real token (or another pragma or
  // comment, or newline).
  // We don't want to count the space as indent.
  skip_space(env);
  reset_newline(env);
  env->state->newline.indent = previous.indent;
  // A pragma may stand between an explicit semicolon and the next item.
  env->state->newline.skip_semi = previous.skip_semi;
  return newline_start(env);
}

// --------------------------------------------------------------------------------------------------------
// Constraints
// --------------------------------------------------------------------------------------------------------

/**
 * Constraint lookahead resolves declaration positions where the same tokens can start different constructs:
 *
 * > class Eq a => Ord a
 * > data A = Show b => B b | Int :+ Int
 * > class C a where type F a = a
 *
 * It scans ahead until it finds `=>` or a clear rejection criterion like `=` or (layout) semicolon, emitting
 * `_cond_context` when a declaration context precedes the head, `_cond_data_infix` when a data constructor is an infix
 * operator application, and `_cond_assoc_tyinst` when an associated `type` declaration is an instance because an `=`
 * without `|` follows.
 * Contexts in types need no lookahead because they are parsed as types followed by `=>`.
 */

/**
 * Result of constraint lookahead.
 */
typedef enum {
  // Continue searching
  CtrUndecided,
  // Clear evidence found that no context or infix class is ahead.
  CtrImpossible,
  // The context arrow `=>` was found.
  CtrArrowFound,
  // An infix operator was found.
  CtrInfixFound,
  // An `=` was found.
  CtrEqualsFound,
  // A `|` was found.
  CtrBarFound,
} CtrResult;

#ifdef TREE_SITTER_DEBUG

static const char *ctr_result_names[] = {
  "undecided",
  "impossible",
  "arrow",
  "infix",
  "equals",
  "bar",
};

#endif

/**
 * Constraint lookahead state.
 */
typedef struct {
  // The amount of characters to skip after an iteration.
  // For example, after lexing a `conid` the next token can be lexed at the end of the identifier.
  uint32_t reset;
  // The number of nested brackets.
  // When this is nonzero, end tokens are not treated as pertaining to the current expression.
  uint32_t brackets;
  // A context arrow was found.
  bool context;
  // A constructor operator, symbolic or backticked, was found.
  bool data_infix;
  bool type_instance;
#ifdef GHC2021_LEXICAL
  uint32_t qualifier_end;
#endif
} CtrState;

/**
 * Increment the bracket count.
 */
static CtrResult ctr_bracket_open(CtrState *state) {
  state->brackets++;
  state->reset = 1;
  return CtrUndecided;
}

/**
 * Decrement the bracket count.
 * If the count was zero already, parsing started inside of brackets that are closed here, so lookahead is terminated.
 */
static CtrResult ctr_bracket_close(CtrState *state) {
  if (state->brackets == 0) return CtrImpossible;
  state->brackets--;
  state->reset = 1;
  return CtrUndecided;
}

/**
 * If the given token is ahead, terminate lookahead unsuccessfully.
 */
static CtrResult ctr_stop_on_token(Env *env, const char * restrict target) {
  return token(env, target) ? CtrImpossible : CtrUndecided;
}

/**
 * Check if the lexed token is `=>` or an infix operator.
 *
 * This is performed only when the current position is not in a bracketed expression, i.e. at top level relative to the
 * initial lexer position.
 * Otherwise the token belongs to a later, nested expression.
 *
 * Certain tokens are proof that no context can start at the current position, like `::` or `forall`, so lookahead is
 * terminated.
 * It is still possible that an infix class can be parsed, for example in this type when starting at the at `C` and
 * terminating at `::`:
 * > `a :: (C + D :: Constraint) => E`
 */
// code-gauge-allow functionNcss -- Constraint lookahead dispatches every token in the current context.
static CtrResult ctr_top(Env *env, Lexed next) {
  switch (next) {
    case LCArrow:
      return CtrArrowFound;
    case LSymop:
    case LSymopSpecial:
    case LTilde:
    case LTick:
      return CtrInfixFound;
    case LBar:
      return CtrBarFound;
    case LArrow:
    case LLArrow:
    case LWhere:
    case LDotDot:
    case LSemi:
      break;
    case LEquals:
    case LTexpCloser:
      switch (peek0(env)) {
        case '=':
          return CtrEqualsFound;
        default:
          break;
      }
      break;
    default:
      switch (peek0(env)) {
        // Symop is processed in `ctr_lookahead_step`, so `=` and `::` can not be a prefix
        case '=':
          return CtrEqualsFound;
        case 0x2200: // ∀
          break;
        case ':':
          if (char1(env, ':')) break;
          return CtrUndecided;
        case 'c':
          return ctr_stop_on_token(env, "class");
        case 'd':
          return ctr_stop_on_token(env, "data");
        case 'f':
          SEQ(ctr_stop_on_token(env, "forall"));
          return ctr_stop_on_token(env, "family");
        case 'i':
          return ctr_stop_on_token(env, "instance");
        case 'n':
          return ctr_stop_on_token(env, "newtype");
        default:
          return CtrUndecided;
      }
  }
  return CtrImpossible;
}

/**
 * Process a lexed token for constraint lookahead:
 * - Update bracket nesting count
 * - Advance over pragmas, strings, chars and conids
 * - Set the reset index for certain tokens
 *
 * If the token wasn't identified to be irrelevant for the lookahead result, and the current bracket nesting level is
 * zero, call `ctr_top`.
 */
// code-gauge-allow functionNcss -- Constraint traversal keeps token-specific cursor transitions in one dispatch.
static CtrResult ctr_lookahead_step(Env *env, CtrState *state, Lexed next) {
#ifdef GHC2021_LEXICAL
  next = dialect_symop(next, env->state->lookahead.offset == state->qualifier_end);
  state->qualifier_end = UINT32_MAX;
#endif
  state->reset = 1;
  switch (next) {
    case LBraceClose:
      return ctr_bracket_close(state);
    case LUnboxedClose:
      SEQ(ctr_bracket_close(state));
      state->reset = 2;
      return CtrUndecided;
    case LBraceOpen:
      return ctr_bracket_open(state);
    case LSymopSpecial:
    case LSymop:
      state->reset = symop_lookahead(env);
      break;
    case LUpper:
      state->reset = conid(env);
#ifdef GHC2021_LEXICAL
      state->qualifier_end = env->state->lookahead.offset + state->reset;
#endif
      return CtrUndecided;
    case LDotId:
      return CtrUndecided;
    case LPragma:
      if (consume_pragma(env)) state->reset = 3;
      return CtrUndecided;
    case LEquals:
    case LTexpCloser:
    case LNothing:
      switch (peek0(env)) {
        case ')':
        case ']':
          return ctr_bracket_close(state);
        case '(':
        case '[':
          return ctr_bracket_open(state);
        case '"':
          state->reset = take_string_literal(env);
          return CtrUndecided;
        case '\'':
          state->reset = take_char_literal(env);
          return CtrUndecided;
        default:
          if (varid_start_char(peek0(env))) state->reset = advance_while(env, 1, is_id_char);
          break;
      }
    default:
      break;
  }
  if (state->brackets != 0) return CtrUndecided;
  return ctr_top(env, next);
}

static Lexed dialect_symop(Lexed token, bool qualifying) {
#ifdef GHC2021_LEXICAL
  if (token == LDollar || token == LHash || token == LLabel || token == LDotOpen || (!qualifying && (token == LDotId || token == LDotSymop))) return LSymop;
#else
  (void)qualifying;
#endif
  return token;
}

/**
 * Main loop for context lookahead.
 *
 * Perform newline lookahead and terminate if the end of the current layout element is encountered.
 * Otherwise use the new end token to detect a context arrow or infix operator.
 * If no termination criterion is fulfilled, reset lookahead and repeat.
 *
 * Newline lookahead skips over extras.
 *
 * A context arrow is always a termination criterion.
 */
// code-gauge-allow functionNcss -- The bounded traversal coordinates its shared context and cursor.
static Symbol constraint_lookahead(Env *env) {
  dbg("type lookahead\n");
  CtrState state = {.reset = 0};
#ifdef GHC2021_LEXICAL
  state.qualifier_end = UINT32_MAX;
#endif
  bool done = false;
  while (!done && not_eof(env)) {
    // Setting indent to 99999 only to not trigger the following termination condition when no newline was advanced over
    Newline newline = {.state = 0, .indent = 99999};
    newline_lookahead(env, &newline);
    if (newline.indent <= current_indent(env) && current_context(env) != Braces) break;
    CtrResult result = ctr_lookahead_step(env, &state, newline.end);
    dbg("type: %s\n", ctr_result_names[result]);
    switch (result) {
      case CtrArrowFound:
        state.context = true;
        done = true;
        break;
      case CtrInfixFound:
        if (char0(env, ':') || char0(env, '`')) state.data_infix = true;
        // Context has precedence, e.g. `instance a + a => A` finds `+` first and would treat that as the class name of
        // the head, then failing on the right operand.
        // An associated type instance with an infix head like `type a + b = c` is recognized only by the `=`.
        done = !valid(env, CONTEXT) && !valid(env, TYPE_INSTANCE);
        break;
      case CtrEqualsFound:
        done = !valid(env, TYPE_INSTANCE);
        state.type_instance = true;
        break;
      case CtrBarFound:
        done = true;
        state.type_instance = false;
        break;
      case CtrImpossible:
        done = true;
      case CtrUndecided:
        break;
    }
    reset_lookahead_to(env, state.reset);
    state.reset = 0;
  }
  if (state.context) SEQ(finish_if_valid(env, CONTEXT, "ctr"));
  if (state.data_infix) SEQ(finish_if_valid(env, DATA_INFIX, "ctr"));
  if (state.type_instance) SEQ(finish_if_valid(env, TYPE_INSTANCE, "ctr"));
  return FAIL;
}

// --------------------------------------------------------------------------------------------------------
// Actions that are executed for interior positions
// --------------------------------------------------------------------------------------------------------

static bool constraint_lookahead_valid(Env *env);

static Symbol process_token_constraint(Env *env, Lexed next) {
  if ((next == LSymopSpecial && peek0(env) != '*') || next == LSymop || next == LHash || next == LLabel) return FAIL;
  if (constraint_lookahead_valid(env)) return constraint_lookahead(env);
  return FAIL;
}

static Symbol sized_integer(Env *env);

static Symbol interior(Env *env, bool whitespace) {
#ifndef GHC2021_LEXICAL
  // No other symbol of this run starts at one of these names where its keyword is valid, so a failed probe ends the run.
  if (valid(env, PROC) && token(env, "proc")) return proc_keyword(env);
  if (valid(env, REC) && token(env, "rec")) return rec_keyword(env);
  if (valid(env, PATTERN) && token(env, "pattern")) return pattern_keyword(env);
#endif
  Lexed next = lex(env, false);
  dbg("interior, column %d, ws %d, token %s\n", column(env), whitespace, token_names[next]);
  bool is_unicode_name = next == LUpper && peek0(env) > 127 && valid(env, NAME);
  if (env->state->quoter && peek0(env) == '|') return FAIL;
  SEQ(arrow_in_guard(env, next));
  SEQ(resolve_semicolon(env, next));
  SEQ(process_token_interior(env, next));
  if (valid(env, SIZED_INTEGER) && peek0(env) >= '0' && peek0(env) <= '9' &&
      !constraint_lookahead_valid(env)) {
    return sized_integer(env);
  }
  SEQ(process_token_symop(env, whitespace, next));
  SEQ(process_token_constraint(env, next));
  SEQ(process_token_splice(env, next));
  if (is_unicode_name) {
    env->state->pending = PendingName;
    return update_state("unicode name");
  }
  return FAIL;
}

#ifndef GHC2021_LEXICAL
static bool magic_hash(Env *env) {
  for (uint32_t i = 0; i < HASH_WIDTH; i++) {
    if (PEEK != '#') return false;
    S_ADVANCE;
  }
  return true;
}
#endif

static Symbol pending_token(Env *env) {
  Pending pending = env->state->pending;
  env->state->pending = NoPending;
  skip_space(env);
  if (pending == PendingDollar) {
    while (PEEK == '$') S_ADVANCE;
    return finish_marked(env, VARSYM, "pending dollar");
  }
  while (is_id_char(PEEK)) S_ADVANCE;
  MARK("pending name");
#ifndef GHC2021_LEXICAL
  while (magic_hash(env)) MARK("pending name");
#endif
  return finish(NAME, "pending name");
}

static bool constraint_lookahead_valid(Env *env) {
  return valid(env, CONTEXT) || valid(env, DATA_INFIX) || valid(env, TYPE_INSTANCE);
}

// --------------------------------------------------------------------------------------------------------
// Initial actions
// --------------------------------------------------------------------------------------------------------

#ifdef HSC_EXT
static Symbol hsc_args(Env *env, Symbol sym, bool line);
#endif

static Symbol pre_ws_commands(Env *env) {
#ifdef HSC_EXT
  if (valid(env, HSC_START_BRACE)) {
    push_context(env, HscBraces, 0);
    return finish(HSC_START_BRACE, "hsc brace");
  }
  if (valid(env, HSC_ARGS_NESTED)) return hsc_args(env, HSC_ARGS_NESTED, false);
  if (valid(env, HSC_ARGS_NEWLINE)) return hsc_args(env, HSC_ARGS_NEWLINE, true);
#endif
  SEQ(texp_context(env));
  SEQ(start_brace(env));
  SEQ(end_brace(env));
  // Leading whitespace must be included in the node.
  if (valid(env, QQ_BODY)) return qq_body(env);
  if (newline_active(env)) SEQ(newline_post(env));
  else if (env->state->newline.state == NResume) SEQ(newline_resume(env));
  return FAIL;
}

static bool skip_quoted_label(TSLexer *lexer);
static bool skip_label_escape(TSLexer *lexer);
static bool skip_label_block_comment(TSLexer *lexer);
static bool skip_label_line_comment(TSLexer *lexer);

// S_ADVANCE would retain the entire label and its trivia in the transient lookahead buffer.
static bool parenthesized_label(Env *env) {
  TSLexer *lexer = env->lexer;
  if (lexer->lookahead == '"') {
    if (!skip_quoted_label(lexer)) return false;
  } else {
    while (is_id_char(lexer->lookahead)) lexer->advance(lexer, false);
  }
  return before_closing_paren(lexer);
}

/**
 * Whether the parenthesis before `(# x` is closed on the same line without a hash before it or a comment inside.
 * The limit keeps the scan linear for nested parentheses on a long line.
 */
static bool hash_section(TSLexer *lexer) {
  uint32_t depth = 0;
  int32_t previous = 0;
  bool string = false;
  for (uint32_t i = 0; i < 256 && !lexer_eof(lexer) && !is_newline(lexer->lookahead); i++) {
    int32_t c = lexer->lookahead;
    lexer->advance(lexer, false);
    if (string && c == '\\') lexer->advance(lexer, false);
    else if (c == '"') string = !string;
    else if (!string && c == '\'' && !is_id_char(previous)) {
      c = lexer->lookahead;
      lexer->advance(lexer, false);
      if (c == '\\') lexer->advance(lexer, false);
      // Without a closing quote, this is a quoted name like `'()`.
      if (lexer->lookahead == '\'') {
        c = '\'';
        lexer->advance(lexer, false);
      }
      else if (c == '(') depth++;
    }
    else if (!string && c == '-' && (previous == '-' || previous == '{')) return false;
    else if (!string && c == '(') depth++;
    else if (!string && c == ')' && depth-- == 0) return previous != '#';
    previous = c;
  }
  return false;
}

static bool before_closing_paren(TSLexer *lexer) {
  while (!lexer_eof(lexer)) {
    while (is_string_gap_space(lexer->lookahead)) lexer->advance(lexer, false);
    switch (lexer->lookahead) {
      case ')': return true;
      case '{':
        if (!skip_label_block_comment(lexer)) return false;
        break;
      case '-':
        if (!skip_label_line_comment(lexer)) return false;
        break;
      default: return false;
    }
  }
  return false;
}

static bool skip_quoted_label(TSLexer *lexer) {
  lexer->advance(lexer, false);
  while (!lexer_eof(lexer)) {
    switch (lexer->lookahead) {
      case '"':
        lexer->advance(lexer, false);
        return true;
      case '\\':
        if (!skip_label_escape(lexer)) return false;
        break;
      default:
        lexer->advance(lexer, false);
    }
  }
  return false;
}

static bool skip_label_escape(TSLexer *lexer) {
  lexer->advance(lexer, false);
  if (is_string_gap_space(lexer->lookahead)) {
    while (is_string_gap_space(lexer->lookahead)) lexer->advance(lexer, false);
    if (lexer->lookahead != '\\') return false;
  } else if (lexer->lookahead == '^') {
    lexer->advance(lexer, false);
  }
  if (lexer_eof(lexer)) return false;
  lexer->advance(lexer, false);
  return true;
}

static bool skip_label_block_comment(TSLexer *lexer) {
  lexer->advance(lexer, false);
  if (lexer->lookahead != '-') return false;
  lexer->advance(lexer, false);
  uint32_t depth = 1;
  while (depth && !lexer_eof(lexer)) {
    int32_t previous = lexer->lookahead;
    lexer->advance(lexer, false);
    if ((previous == '{' && lexer->lookahead == '-') || (previous == '-' && lexer->lookahead == '}')) {
      depth = previous == '{' ? depth + 1 : depth - 1;
      lexer->advance(lexer, false);
    }
  }
  if (depth) return false;
  return true;
}

static bool skip_label_line_comment(TSLexer *lexer) {
  lexer->advance(lexer, false);
  if (lexer->lookahead != '-') return false;
  while (lexer->lookahead == '-') lexer->advance(lexer, false);
  if (symop_char(lexer->lookahead)) return false;
  while (!lexer_eof(lexer) && !is_newline(lexer->lookahead)) lexer->advance(lexer, false);
  return true;
}

static unsigned integer_radix(TSLexer *lexer, int32_t first);
static bool integer_digit(int32_t c, unsigned radix);
static bool primitive_integer_type(TSLexer *lexer);

static Symbol scan_main(Env *env) {
  if (env->state->pending != NoPending) return pending_token(env);
  MARK("main");
  SEQ(pre_ws_commands(env));
  bool whitespace = skip_space(env);
#ifdef HSC_EXT
  if (PEEK == '#' && valid(env, HSC_HASH)) MARK("hsc hash boundary");
#endif
  if (is_newline(PEEK)) return newline_first(env);
  else if (not_eof(env)) return interior(env, whitespace);
  return FAIL;
}

static Symbol sized_integer(Env *env) {
  TSLexer *lexer = env->lexer;
  int32_t first = peek0(env);
  S_ADVANCE;
  unsigned radix = integer_radix(lexer, first);
  bool last_digit = radix == 10;
  while (integer_digit(lexer->lookahead, radix) || lexer->lookahead == '_') {
    last_digit = lexer->lookahead != '_';
    lexer->advance(lexer, false);
  }
  if (!last_digit || lexer->lookahead != '#') return FAIL;
  lexer->advance(lexer, false);
#ifdef HSC_EXT
  if (lexer->lookahead != '#') return FAIL;
  lexer->advance(lexer, false);
#endif
  if (!primitive_integer_type(lexer)) return FAIL;
  return finish_marked(env, SIZED_INTEGER, "sized integer");
}

static unsigned integer_radix(TSLexer *lexer, int32_t first) {
  if (first != '0') return 10;
  unsigned radix;
  switch (lexer->lookahead) {
    case 'b': case 'B': radix = 2; break;
    case 'o': case 'O': radix = 8; break;
    case 'x': case 'X': radix = 16; break;
    default: return 10;
  }
  lexer->advance(lexer, false);
  return radix;
}

static bool integer_digit(int32_t c, unsigned radix) {
  if (c >= '0' && c <= '9') return (unsigned) (c - '0') < radix;
  return radix == 16 && ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'));
}

static bool primitive_integer_width(const char *width);

static bool primitive_integer_type(TSLexer *lexer) {
  char name[7] = {0};
  unsigned length = 0;
  while (is_id_char(lexer->lookahead)) {
    if (length == sizeof(name) - 1 || lexer->lookahead > 127) return false;
    name[length++] = (char) lexer->lookahead;
    lexer->advance(lexer, false);
  }
  if (name[0] == 'I' && name[1] == 'n' && name[2] == 't') return primitive_integer_width(name + 3);
  if (name[0] == 'W' && name[1] == 'o' && name[2] == 'r' && name[3] == 'd') return primitive_integer_width(name + 4);
  return false;
}

static bool primitive_integer_width(const char *width) {
  if (width[0] == '\0') return true;
  if (width[1] == '\0') return width[0] == '8';
  if (width[2] != '\0') return false;
  return (width[0] == '1' && width[1] == '6')
    || (width[0] == '3' && width[1] == '2')
    || (width[0] == '6' && width[1] == '4');
}


static bool process_result(Env *env, Symbol result) {
  // An unterminated comment extends to the end of the input as the error sentinel, which no parse state accepts, so
  // the parser reports it as an error without lexing its content again.
  if (result == UNTERMINATED_COMMENT) {
    env->lexer->result_symbol = FAIL;
    return true;
  }
  if (result == FAIL && is_eof(env) && no_lookahead(env)) {
    MARK("eof whitespace");
    // Inlined `end_layout` because of perf glitch
    if (valid(env, END) && is_layout_context(env)) result = end_layout_unchecked(env, "eof");
    else if (valid(env, SEMICOLON)) result = finish(SEMICOLON, "eof");
    else {
      result = force_end_context(env);
      if (result == FAIL) {
        dbg("eof | context cap: %d | lookahead cap: %d\n",
          env->state->contexts.capacity, env->state->lookahead.capacity);}
    }
  }
  return set_result_symbol(env, result);
}


static bool scan(Env *env) {
  if(after_error(env)) { dbg("error recovery\n"); return false; }
#ifdef TREE_SITTER_DEBUG
  debug_init(env);
#endif
  Symbol result = scan_main(env);
#ifdef TREE_SITTER_DEBUG
  bool scanned = process_result(env, result);
  debug_finish(env, scanned ? (Symbol) env->lexer->result_symbol : FAIL);
  return scanned;
#else
  return process_result(env, result);
#endif
}

// --------------------------------------------------------------------------------------------------------
// API
// --------------------------------------------------------------------------------------------------------

enum {
  ContextRepeat = 1 << 4,
  ContextIndent = 1 << 5,
  ContextReference = 1 << 6,
  ContextPattern = ContextReference | 2,
  ContextSearchWindow = 64,
  ContextSortMask = ContextRepeat - 1,
  ContextClauseShift = 7,
};

_Static_assert(NoContext <= ContextSortMask, "Context sorts must fit in the serialized tag");
_Static_assert(NResume < 4, "Newline states must fit in the serialized flags");

typedef struct {
  uint32_t count;
  uint32_t distance;
  int32_t indent_delta;
} ContextMatch;

static bool serialize_contexts(const Contexts *contexts, char *buffer, unsigned *length, bool compress);
static void deserialize_payload(State *state, const char *cursor, const char *end);
static void deserialize_context_run(Contexts *contexts, uint32_t tag, const char **cursor, const char *end);
static bool serialize_context(char *buffer, unsigned *length, Context context, uint32_t count);
static bool serialize_context_reference(char *buffer, unsigned *length, ContextMatch match);
static void deserialize_context_reference(Contexts *contexts, const char **cursor, const char *end);
static inline bool serialize_uint(char *buffer, unsigned *length, uint32_t value);
static inline uint32_t deserialize_uint(const char **cursor, const char *end);
static ContextMatch context_match(const Contexts *contexts, uint32_t start);
static ContextMatch context_match_at_distance(const Contexts *contexts, uint32_t start, uint32_t distance);

void *tree_sitter_haskell_external_scanner_create() {
  State *state = ts_calloc(1, sizeof(State));
  array_reserve(&state->contexts, 8);
  array_reserve(&state->lookahead, 8);
  return state;
}

bool tree_sitter_haskell_external_scanner_scan(void *payload, TSLexer *lexer, const bool *valid_symbols) {
  Env env = env_new(lexer, valid_symbols, (State*) payload);
  return scan(&env);
}

unsigned tree_sitter_haskell_external_scanner_serialize(void *payload, char *buffer) {
  State *state = (State *) payload;
  Newline newline = state->newline;
  assert(newline.state != NInactive || (newline.end == 0 && newline.indent == 0));
  unsigned length = 0;
  uint32_t flags = newline.state | (newline.eof << 2) | (newline.no_semi << 3)
    | (newline.skip_semi << 4) | (newline.unsafe << 5)
    | (state->initialized << 6) | (state->pending << 7) | (state->quoter << 9);
  if (!serialize_uint(buffer, &length, flags)) return 0;
  if (newline.state != NInactive
      && (!serialize_uint(buffer, &length, newline.end)
          || !serialize_uint(buffer, &length, newline.indent))) return 0;
  unsigned prefix = length;
  if (serialize_contexts(&state->contexts, buffer, &length, false)) return length;
  length = prefix;
  return serialize_contexts(&state->contexts, buffer, &length, true) ? length : 0;
}

void tree_sitter_haskell_external_scanner_deserialize(void *payload, const char *buffer, unsigned length) {
  State *state = (State *) payload;
  state->contexts.size = 0;
  state->initialized = false;
  state->pending = NoPending;
  state->quoter = false;
  state->newline = (Newline) {.state = NResume};
  if (length > 0) deserialize_payload(state, buffer, buffer + length);
  state->lookahead.size = 0;
  state->lookahead.offset = 0;
}

static void deserialize_payload(State *state, const char *cursor, const char *end) {
  uint32_t flags = deserialize_uint(&cursor, end);
  state->initialized = flags & 64;
  state->pending = (flags >> 7) & 3;
  state->quoter = flags & 512;
  uint32_t newline_state = flags & 3;
  uint32_t newline_end = 0;
  uint32_t newline_indent = 0;
  if (newline_state != NInactive) {
    newline_end = deserialize_uint(&cursor, end);
    newline_indent = deserialize_uint(&cursor, end);
  }
  state->newline = (Newline) {
    .state = newline_state,
    .end = newline_end,
    .indent = newline_indent,
    .eof = flags & 4,
    .no_semi = flags & 8,
    .skip_semi = flags & 16,
    .unsafe = flags & 32,
  };
  while (cursor < end) {
    uint32_t tag = deserialize_uint(&cursor, end);
    if (tag == ContextPattern) {
      Context marker = {.sort = NoContext};
      marker.pattern_width = deserialize_uint(&cursor, end);
      marker.extra_cycles = deserialize_uint(&cursor, end);
      array_push(&state->contexts, marker);
    }
    else if (tag == ContextReference) deserialize_context_reference(&state->contexts, &cursor, end);
    else deserialize_context_run(&state->contexts, tag, &cursor, end);
  }
}

static void deserialize_context_run(Contexts *contexts, uint32_t tag, const char **cursor, const char *end) {
  uint32_t count = (tag & ContextRepeat) ? deserialize_uint(cursor, end) + 1 : 1;
  Context context = {
    .sort = tag & ContextSortMask,
    .clauses = tag >> ContextClauseShift,
    .indent = (tag & ContextIndent) ? deserialize_uint(cursor, end) : 0,
    .count = count,
  };
  array_push(contexts, context);
}

void tree_sitter_haskell_external_scanner_destroy(void *payload) {
  State *state = (State*) payload;
  array_delete(&state->contexts);
  array_delete(&state->lookahead);
  ts_free(state);
}

static bool serialize_contexts(const Contexts *contexts, char *buffer, unsigned *length, bool compress) {
  for (uint32_t i = 0; i < contexts->size;) {
    Context context = *array_get(contexts, i);
    ContextMatch match = compress ? context_match(contexts, i) : (ContextMatch) {.count = 1};
    bool written = match.distance
      ? serialize_context_reference(buffer, length, match)
      : serialize_context(buffer, length, context, context.count);
    if (!written) return false;
    i += match.count;
  }
  return true;
}

static bool serialize_context(char *buffer, unsigned *length, Context context, uint32_t count) {
  if (context.sort == NoContext) {
    return serialize_uint(buffer, length, ContextPattern)
      && serialize_uint(buffer, length, context.pattern_width)
      && serialize_uint(buffer, length, context.extra_cycles);
  }
  uint32_t tag = context.sort | (count > 1 ? ContextRepeat : 0) | (context.indent > 0 ? ContextIndent : 0)
    | (context.clauses << ContextClauseShift);
  return serialize_uint(buffer, length, tag)
    && (count == 1 || serialize_uint(buffer, length, count - 1))
    && (context.indent == 0 || serialize_uint(buffer, length, context.indent));
}

static bool serialize_context_reference(char *buffer, unsigned *length, ContextMatch match) {
  uint32_t delta = ((uint32_t) match.indent_delta << 1) ^ -(uint32_t) (match.indent_delta < 0);
  return serialize_uint(buffer, length, ContextReference)
    && serialize_uint(buffer, length, match.distance)
    && serialize_uint(buffer, length, match.count)
    && serialize_uint(buffer, length, delta);
}

static void deserialize_context_reference(Contexts *contexts, const char **cursor, const char *end) {
  uint32_t distance = deserialize_uint(cursor, end);
  uint32_t count = deserialize_uint(cursor, end);
  uint32_t encoded_delta = deserialize_uint(cursor, end);
  int64_t delta = encoded_delta & 1 ? -(int64_t) (encoded_delta >> 1) - 1 : encoded_delta >> 1;
  assert(distance > 0 && distance <= contexts->size);
  array_reserve(contexts, contexts->size + count);
  for (uint32_t i = 0; i < count; i++) {
    Context context = contexts->contents[contexts->size - distance];
    if (context.indent) {
      int64_t indent = (int64_t) context.indent + delta;
      assert(indent > 0 && indent <= UINT32_MAX);
      context.indent = (uint32_t) indent;
    }
    contexts->contents[contexts->size++] = context;
  }
}

static inline bool serialize_uint(char *buffer, unsigned *length, uint32_t value) {
  if (value < 128) {
    if (*length == TREE_SITTER_SERIALIZATION_BUFFER_SIZE) return false;
    buffer[(*length)++] = (char) value;
    return true;
  }
  do {
    if (*length == TREE_SITTER_SERIALIZATION_BUFFER_SIZE) return false;
    uint8_t byte = value & 127;
    value >>= 7;
    buffer[(*length)++] = byte | (value ? 128 : 0);
  } while (value);
  return true;
}

static inline uint32_t deserialize_uint(const char **cursor, const char *end) {
  assert(*cursor < end);
  uint8_t first = (uint8_t) *(*cursor)++;
  if (first < 128) return first;
  uint32_t value = first & 127;
  unsigned shift = 7;
  uint8_t byte;
  do {
    assert(*cursor < end && shift < 32);
    byte = (uint8_t) *(*cursor)++;
    value |= (uint32_t) (byte & 127) << shift;
    shift += 7;
  } while (byte & 128);
  return value;
}

static ContextMatch context_match(const Contexts *contexts, uint32_t start) {
  for (uint32_t distance = 1; distance <= start && distance <= ContextSearchWindow; distance++) {
    ContextMatch match = context_match_at_distance(contexts, start, distance);
    if (match.count >= 5) return match;
  }
  return (ContextMatch) {.count = 1};
}

static ContextMatch context_match_at_distance(const Contexts *contexts, uint32_t start, uint32_t distance) {
  ContextMatch match = {.distance = distance};
  bool matched_indent = false;
  while (match.count < contexts->size - start) {
    Context current = *array_get(contexts, start + match.count);
    Context previous = *array_get(contexts, start + match.count - distance);
    if (current.extra_cycles != previous.extra_cycles || current.pattern_width != previous.pattern_width
        || current.sort != previous.sort || current.clauses != previous.clauses || current.count != previous.count
        || (current.indent == 0) != (previous.indent == 0)) break;
    if (current.indent) {
      int64_t difference = (int64_t) current.indent - previous.indent;
      if (difference < INT32_MIN || difference > INT32_MAX
          || (matched_indent && difference != match.indent_delta)) break;
      match.indent_delta = (int32_t) difference;
      matched_indent = true;
    }
    match.count++;
  }
  return match;
}
