const sep1 = (s, rule) => seq(rule, repeat(seq(s, rule)))

const sep2 = (s, rule) => seq(rule, repeat1(seq(s, rule)))

const sep = (s, rule) => optional(sep1(s, rule))

/**
 * CPP removes a backslash before a line break, so a CPP file may leave a gap open or put a break inside its delimiter.
 */
const string_gap = /\\(?:(?:\\\r?\n)?\p{White_Space}+\\|\p{White_Space}+[^"\\\p{White_Space}])/

const quoted_string = (character, escape) => seq(
  '"',
  repeat(choice(character, escape, string_gap)),
  '"',
)

const parens = ($, ...rule) => seq($._paren_open, ...rule, $._paren_close)

const braces = ($, ...rule) => seq('{', $._cmd_brace_open, ...rule, '}', $._cmd_brace_close)

const brackets = ($, ...rule) => seq($._bracket_open, ...rule, $._bracket_close)

const ticked = (...rule) => seq('`', ...rule, '`')

const promoted = (...rule) => seq('\'', ...rule)

const prefix_at = ($, ...rule) => prec('prefix', seq($._prefix_at, ...rule))

const layout = ($, rule) => layout_sort($, $._cmd_layout_start, rule)

/**
 * The start rule must be a `_cmd_layout_<type>` external so the scanner can push a layout context.
 * Layout-start externals make the scanner record the current column; conditional end and semicolon tokens compare it.
 */
const layout_sort = ($, start, rule) => layout_block($, start, optional(seq(
  optional($._semi),
  sep1($._semi, rule),
  optional($._semi),
)))

/**
 * The scanner emits a layout-start token unconditionally after layout introducers, including single-element alternatives.
 */
const layout_single = ($, rule) => layout_block($, $._cmd_layout_start, rule)

const layout_block = ($, start, ...rules) => seq(
  choice(start, alias($._cmd_layout_start_explicit, '{')),
  ...rules,
  $._layout_end,
)

const unboxed = ($, ...rules) => seq($._unboxed_open, ...rules, $._unboxed_close)

const unboxed_sum = rule => choice(
  seq(repeat1('|'), rule, repeat('|')),
  seq(rule, repeat1('|')),
)

const tuple_parens = ($, unboxed_syntax, ...rule) => unboxed_syntax
  ? choice(parens($, ...rule), unboxed($, ...rule))
  : parens($, ...rule)

const optional_where = ($, rule) => optional(seq($._where, optional(rule)))

const qualified = ($, id) => prec('qualified-id', seq(
  field('module', alias($._qualifying_module, $.module)),
  field('id', id),
))

const context = $ => optional(field('context', $.context))

const forall = $ => optional(field('forall', $.forall))

module.exports = {
  sep1,
  sep2,
  sep,
  quoted_string,
  string_gap,
  parens,
  braces,
  brackets,
  ticked,
  promoted,
  prefix_at,
  layout_block,
  layout_sort,
  layout_single,
  layout,
  unboxed,
  unboxed_sum,
  tuple_parens,
  optional_where,
  qualified,
  context,
  forall,
}
