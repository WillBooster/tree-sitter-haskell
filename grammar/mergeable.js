/**
 * Externals that parse states accepting them may be merged with states that do not, which shrinks the parse table.
 * The scanner emits each only where its text decides the token by itself, except beside the tokens in `unless`:
 * they can start with the same text, or the scanner picks between them by checking which are valid.
 * A scanner change that makes a token depend on the validity of another belongs here too. Only a comparison of the
 * trees of the `script/parse-examples` files catches an omission in general.
 */
module.exports = {
  mergeableExternals: $ => [
    ...['where', 'in', 'arrow', 'bar', 'deriving', 'equals'].map(name => ({
      token: $[`_phantom_${name}`],
      unless: [$._cond_layout_end],
    })),
    {
      token: $._phantom_linear_arrow,
      unless: [$._cond_layout_end, $._varsym, $._cond_left_section_op],
    },
    { token: $._cond_quote_start, unless: ['['] },
    $._cond_splice,
    { token: $._cond_qual_dot, unless: ['.', '..', $._varsym, $._cond_left_section_op] },
    { token: $._cond_tight_dot, unless: ['.', $._cond_qual_dot, $._varsym] },
    { token: $._cond_prefix_dot, unless: ['.', $._varsym, $._cond_left_section_op] },
    { token: $._cond_dotdot, unless: ['..', $._cond_qual_dot] },
    ...['tight_at', 'prefix_at', 'tight_bang', 'prefix_bang', 'tight_tilde', 'prefix_tilde', 'prefix_percent'].map(name => ({
      token: $[`_cond_${name}`],
      unless: [$._varsym, $._cond_left_section_op],
    })),
    { token: $._cond_qualified_op, unless: [$.name] },
    // The body of a quasiquote can start with an operator character, so the bar before it must not extend to `|#`.
    { token: $._cond_left_section_op, unless: [$.name, '.', '|'] },
    {
      token: $._cond_no_section_op,
      unless: [$.name, $._varsym, $._consym, '|', '`', '*', '-', $._cond_minus, $._cond_qualified_op],
    },
    {
      token: $._varsym,
      unless: [$._cond_layout_end, $._cond_prefix_percent, $._cond_prefix_dot, $._phantom_linear_arrow, '.', '|'],
    },
    { token: $._cond_minus, unless: ['-'] },
    { token: $._consym, unless: [$._cond_layout_end] },
    { token: $._cmd_unboxed_end, unless: [$._varsym, $._cond_left_section_op] },
    { token: $._sized_integer, unless: [$._integer_literal] },
    { token: $._proc_keyword, unless: [$.variable] },
    { token: $._cond_layout_semicolon, unless: [';', $._cond_layout_end, eof()] },
  ],
}
