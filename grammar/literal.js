const {
  parens,
  brackets,
  unboxed,
  quoted_string,
  string_gap,
} = require('./util.js')

const decimal = /[0-9][0-9_]*/
const exponent = /[eE][+-]?[0-9_]+/
const hex_prefix = /0[xX]_*/
const hex_digits = /[0-9a-fA-F](?:_*[0-9a-fA-F])*/
const hex_exponent = /_*[pP][+-]?[0-9](?:_*[0-9])*/


module.exports = (hashSuffix = /##?/) => {
  const magic_hash = rule => hashSuffix ? token(seq(rule, optional(token.immediate(hashSuffix)))) : token(rule)
  return {

  float: _ => magic_hash(
    choice(
      seq(
        decimal,
        choice(seq(/\.[0-9_]+/, optional(exponent)), exponent),
      ),
      seq(
        hex_prefix,
        hex_digits,
        choice(seq('.', hex_digits, optional(hex_exponent)), hex_exponent),
      ),
    ),
  ),

  char: _ => magic_hash(
    choice(
      /'[^'\r\n\f]'/,
      seq("'\\", choice("'", /[^'\p{White_Space}]+/), "'"),
    ),
  ),

  string: _ => magic_hash(
    choice(
      quoted_string(/[^\\"\n]/, /\\(\^)?./),
      seq(
        '"""',
        repeat(seq(
          optional(/""?/),
          choice(/[^\\"]/, /\\(?:\^[@-_]|[^\p{White_Space}^])/, string_gap),
        )),
        '"""',
      ),
    ),
  ),

  _integer_literal: _ => magic_hash(decimal),
  _binary_literal: _ => magic_hash(/0[bB][01_]+/),
  _octal_literal: _ => magic_hash(/0[oO][0-7]+/),

  _hex_literal: _ => magic_hash(seq(hex_prefix, hex_digits)),

  integer: $ => choice(
    ...(hashSuffix ? [$._sized_integer] : []),
    $._binary_literal,
    $._integer_literal,
    $._octal_literal,
    $._hex_literal,
  ),

  _stringly: $ => choice(
    $.string,
    $.char,
  ),

  _number: $ => choice(
    $.integer,
    $.float,
  ),

  _plist: $ => brackets($),

  unit: $ => parens($),
  unboxed_unit: $ => unboxed($),

  prefix_tuple: $ => parens($, repeat1(',')),
  prefix_unboxed_tuple: $ => unboxed($, repeat1(',')),
  prefix_unboxed_sum: $ => unboxed($, repeat1($._unboxed_bar)),

  literal: $ => choice(
    $._stringly,
    $._number,
  ),

  _unit_cons: $ => choice(
    $.unit,
    $.unboxed_unit,
  ),

  _tuple_cons: $ => choice(
    $.prefix_tuple,
    $.prefix_unboxed_tuple,
    $.prefix_unboxed_sum,
  ),

}
}
