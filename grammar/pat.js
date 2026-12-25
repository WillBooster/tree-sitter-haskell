const {
  sep1,
  sep2,
  sep,
  parens,
  braces,
  brackets,
  tuple_parens,
  unboxed: unboxed_delimited,
  unboxed_sum,
} = require('./util.js')

module.exports = (unboxed = true) => ({

  // ------------------------------------------------------------------------
  // tuples and parens
  // ------------------------------------------------------------------------

  _pat_parens: $ => tuple_parens($, unboxed, field('pattern', $._pat_texp)),

  _pat_tuple_elems: $ => sep2(',', field('element', $._pat_texp)),

  _pat_tuple: $ => tuple_parens($, unboxed, $._pat_tuple_elems),

  _pat_unboxed_sum: $ => unboxed_delimited($, unboxed_sum(field('element', $._pat_texp))),

  _pat_or: $ => parens($, sep2(';', field('alternative', $._pat_texp))),

  _pat_list: $ => brackets($, sep1(',', field('element', $._pat_texp))),

  // ------------------------------------------------------------------------
  // record
  // ------------------------------------------------------------------------

  _pat_record: $ => prec('record', seq(
    field('constructor', $.pattern_operand),
    braces($, sep(',', field('field', $.field_pattern))),
  )),

  // ------------------------------------------------------------------------
  // misc
  // ------------------------------------------------------------------------

  _pat_name: $ => choice(
    prec('pat-name', $._var),
    prec('pat-con', choice($._con, $._qcon)),
  ),

  _pat_as: $ => prec('prefix', seq(field('bind', $.variable), $._tight_at, field('pattern', $.pattern_operand))),

  _pat_wildcard: _ => '_',

  _pat_strict: $ => prec('prefix', seq($._any_prefix_bang, field('pattern', $.pattern_operand))),

  _pat_irrefutable: $ => prec('prefix', seq($._any_prefix_tilde, field('pattern', $.pattern_operand))),

  // ------------------------------------------------------------------------
  // application
  // ------------------------------------------------------------------------

  _pat_apply_arg: $ => choice(
    $.pattern_operand,
    alias($._at_type, $.type_binder),
  ),

  /**
   * Only constructors head a pattern application, so a statement or declaration like `f x` stops being a pattern
   * candidate at its second token instead of keeping a runtime conflict alive.
   */
  _pat_head: $ => prec('pat-head', choice($._con, $._qcon, $.unit, $.prefix_tuple, alias($._pat_apply, $.apply))),

  _pat_apply: $ => prec.left('apply', seq(
    field('function', $._pat_head),
    field('argument', $._pat_apply_arg),
  )),

  // ------------------------------------------------------------------------
  // operators
  // ------------------------------------------------------------------------

  _pat_negation: $ => seq('-', field('number', $._number)),

  _pat_infix_operator: $ => seq(
    optional($._cond_no_section_op),
    field('operator', choice(
      $.constructor_operator,
      $._conids_ticked,
      seq($._cond_qualified_op, $._qconsym),
    )),
  ),

  _pat_infix_chain: $ => prec.right('infix', seq(
    field('operand', $.pattern_operand),
    repeat1(prec.right('infix', seq($._pat_infix_operator, field('operand', $.pattern_operand)))),
  )),

  // ------------------------------------------------------------------------
  // top level
  // ------------------------------------------------------------------------

  pattern_operand: $ => choice(
    alias($._pat_negation, $.negation),
    prec('pat-con', alias($._pat_apply, $.apply)),
    $._pat_name,
    alias($._pat_as, $.as),
    alias($._pat_record, $.record),
    alias($._pat_wildcard, $.wildcard),
    alias($._pat_parens, $.parens),
    alias($._pat_tuple, $.tuple),
    ...(unboxed ? [alias($._pat_unboxed_sum, $.unboxed_sum)] : []),
    alias($._pat_or, $.or_pattern),
    alias($._pat_list, $.list),
    alias($._plist, $.list),
    alias($._pat_strict, $.strict),
    alias($._pat_irrefutable, $.irrefutable),
    $.explicit_type,
    prec('pat-con', $._universal),
  ),

  pattern: $ => choice(
    alias($._pat_infix_chain, $.infix_chain),
    $.pattern_operand,
  ),

  _pat_signature: $ => prec.right('annotated', seq(
    field('pattern', $.pattern),
    $._type_annotation,
  )),

  _pat: $ => choice(
    alias($._pat_signature, $.signature),
    prec.right($.pattern),
  ),

  view_pattern: $ => seq(field('expression', $._exp), $._arrow, field('pattern', $._pat_texp)),

  _pat_texp: $ => choice(
    alias($.view_pattern, $.view_pattern),
    $._pat,
  ),

  field_pattern: $ => choice(
    alias('..', $.wildcard),
    seq(field('field', $._field_names), optional(seq('=', field('pattern', $._pat_texp)))),
  ),
  patterns: $ => repeat1(prec('patterns', $._pat_apply_arg)),
})
