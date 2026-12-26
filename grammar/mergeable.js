/**
 * Externals that parse states accepting them may be merged with states that do not, which shrinks the parse table.
 * The scanner emits each only where its text decides the token by itself, except beside the tokens in `unless`:
 * they can start with the same text, or the scanner picks between them by checking which are valid.
 * A scanner change that makes a token depend on the validity of another belongs here too. Only a comparison of the
 * trees of the `script/parse-examples` files catches an omission in general.
 */
module.exports = {
  mergeableExternals: $ => [
    { token: $._cond_layout_end, unless: [$._phantom_in] },
    $._cond_layout_end_explicit,
    $._cond_else,
    $._cond_of,
    { token: $._phantom_in, unless: [$._cond_layout_end] },
    $._phantom_arrow,
    { token: $._cond_quote_start, unless: ['['] },
    $._cond_splice,
    { token: $._cond_qual_dot, unless: ['.', '..'] },
    { token: $._cond_tight_dot, unless: ['.'] },
    { token: $._cond_prefix_dot, unless: ['.'] },
    $._cond_dotdot,
    $._cond_tight_at,
    $._cond_prefix_at,
    ...['tight_bang', 'prefix_bang', 'tight_tilde', 'prefix_tilde'].map(name => ({
      token: $[`_cond_${name}`],
      unless: [$._cond_minus, $._varsym],
    })),
    $._cond_prefix_percent,
    $._cond_qualified_op,
    $._cond_left_section_op,
    $._section_varsym,
    $._section_consym,
    $._closing_star,
    { token: $._varsym, unless: ['.'] },
    $._cond_minus,
    $._consym,
    $._cmd_unboxed_end,
    { token: $._sized_integer, unless: [$._integer_literal] },
    $._proc_keyword,
    $._cond_layout_semicolon,
    $.name,
  ],
}
