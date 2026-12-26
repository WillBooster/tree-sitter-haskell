const {
  parens,
  qualified,
} = require('./util.js')

module.exports = {

  // ------------------------------------------------------------------------
  // var
  // ------------------------------------------------------------------------

  _operator_qual_dot_head: $ => seq($._cond_qual_dot, $._varsym),

  operator: $ => choice(
    seq(optional($._cond_prefix_dot), $._varsym),
    '*',
  ),

  // Types use `operator` alone, since the arrow is a function arrow there.
  _linear_arrow_operator: $ => alias($._linear_arrow, $.operator),

  _operator_alias: $ => choice($.operator, $._linear_arrow_operator),

  _parenthesized_star: $ => alias($._closing_star, '*'),

  _operator_minus: $ => alias('-', $.operator),

  _varsym_prefix: $ => parens(
    $,
    choice(
      $._operator_alias,
      alias($._parenthesized_star, $.operator),
      $._operator_minus,
      alias($._operator_qual_dot_head, $.operator),
    ),
  ),

  _pvarsym: $ => alias($._varsym_prefix, $.prefix_id),

  _qualified_varsym: $ => qualified($, choice($._operator_alias, $._operator_minus)),
  _qvarsym: $ => alias($._qualified_varsym, $.qualified),

  _qvarsym_prefix: $ => parens($, $._qvarsym),
  _pqvarsym: $ => alias($._qvarsym_prefix, $.prefix_id),

  // ------------------------------------------------------------------------
  // con
  // ------------------------------------------------------------------------

  constructor_operator: $ => $._consym,

  _constructor_operator_alias: $ => $.constructor_operator,

  _consym_prefix: $ => parens($, $.constructor_operator),
  _pconsym: $ => alias($._consym_prefix, $.prefix_id),

  _qualified_consym: $ => qualified($, $.constructor_operator),
  _qconsym: $ => alias($._qualified_consym, $.qualified),

  _qconsym_prefix: $ => parens($, $._qconsym),
  _pqconsym: $ => alias($._qconsym_prefix, $.prefix_id),

  // ------------------------------------------------------------------------
  // op
  // ------------------------------------------------------------------------

  _sym: $ => choice($._operator_alias, $._constructor_operator_alias),

  _sym_prefix: $ => choice($._pvarsym, $._pconsym),

  _qsym: $ => choice($._qvarsym, $._qconsym),

  _pqsym: $ => choice($._pqvarsym, $._pqconsym),

}
