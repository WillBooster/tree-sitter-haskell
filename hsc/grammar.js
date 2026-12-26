const haskell = require('../grammar.js')
const literal = require('../grammar/literal.js')
const lexeme = require('../grammar/lexeme.js')
const { identifierRanges } = require('../grammar/unicode.js')

const directiveName = new RegExp(
  String.raw`[a-zA-Z_${identifierRanges}](?:[a-zA-Z0-9_${identifierRanges}]|\\\r?\n)*`,
  'u',
)

const braced = ($, close) => seq(
  $._cond_hsc_hash,
  '#',
  optional($._hsc_name_space),
  token.immediate('{'),
  $._cmd_hsc_brace_open,
  optional($._hsc_braced_space),
  field('name', $.hsc_directive_name),
  field('body', alias($.hsc_args_nested, $.hsc_args)),
  close,
  $._cmd_brace_close,
)

module.exports = grammar(haskell, {
  name: 'hsc',

  externals: ($, previous) => [
    ...previous.slice(0, -1),
    $._cmd_hsc_brace_open,
    $._cond_hsc_hash,
    $.hsc_args_nested,
    $.hsc_args_newline,
    previous[previous.length - 1],
  ],

  conflicts: ($, previous) => [
    ...previous,
    [$._foreign_safety, $.entity],
  ],

  rules: {
    ...literal(/(?:##){1,2}/),
    ...lexeme('##'),

    _foreign_calling_convention: ($, previous) => choice(previous, $.hsc),
    _foreign_safety: ($, previous) => choice(previous, $.hsc),
    _ie_entity: ($, previous) => choice(previous, $.hsc),
    entity: ($, previous) => choice(previous, $.hsc),
    _var: ($, previous) => choice(previous, $.hsc),
    _tycon: ($, previous) => choice(previous, $.hsc),
    _decl_con: ($, previous) => choice(previous, $.hsc),

    hsc: $ => choice(
      // A magic hash suffix after the brace makes the directive an unboxed literal.
      braced($, choice('}', '}##', '}####')),
      seq(
        $._cond_hsc_hash,
        '#',
        optional($._hsc_name_space),
        field('name', $.hsc_directive_name),
        field('body', alias($.hsc_args_newline, $.hsc_args)),
      ),
    ),
    _hsc_name_space: _ => token.immediate(/(?:[\t\v\f\r\p{Zs}\x85\u2028\u2029]|\\\r?\n)+/),
    _hsc_braced_space: _ => token.immediate(/(?:\p{White_Space}|\\\r?\n)+/),
    hsc_directive_name: _ => token.immediate(prec(-1, directiveName)),
  },
})
