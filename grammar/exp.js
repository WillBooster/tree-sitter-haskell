const {
  sep1,
  sep,
  parens,
  braces,
  brackets,
  layout_sort,
  layout,
  tuple_parens,
  unboxed,
  unboxed_sum,
  qualified,
} = require('./util.js')

// code-gauge-allow functionCognitiveComplexity -- The dialect selects expression alternatives together.
module.exports = (extensions = true) => ({

  // ------------------------------------------------------------------------
  // names
  // ------------------------------------------------------------------------

  _exp_name: $ => choice(
    $._cons,
    $._vars,
    $.variable,
    alias($._tycon_arrow, $.prefix_id),
    $.implicit_variable,
    ...(extensions ? [$.label] : []),
  ),

  _exp_typed_hole: _ => '_',

  _exp_th_quoted_name: $ => choice(
    seq('\'', field('name', choice(
      $._vars,
      $._cons,
      $.unit,
      alias($._plist, $.list),
      $.prefix_tuple,
    ))),
    prec('prefix', seq('\'\'', field('type', $.type))),
  ),

  // ------------------------------------------------------------------------
  // tuples and parens
  // ------------------------------------------------------------------------

  _exp_parens: $ => tuple_parens($, extensions, field('expression', $._exp)),

  /**
   * The brackets around a control operator applied to commands in arrow notation, like `(| handler (f -< x) |)`.
   */
  _exp_arrow_form: $ => seq($._paren_open, '|', field('expression', $._exp), '|)', $._cmd_texp_end),

  // Having this separate reduces size by ~15kB
  _exp_tuple_elems: $ => seq(
    choice(
      seq(repeat1(','), field('element', $._exp)),
      seq(field('element', $._exp), ',', optional(field('element', $._exp))),
    ),
    repeat(seq(',', optional(field('element', $._exp))))
  ),

  /**
    * This needs to be disambiguated from `prefix_tuple`, which is a constructor with _only_ commas.
    * Tuple sections aren't allowed in patterns.
    *
    * Since tuple expressions can contain singular expressions in sections like `(a,)` and `(,a)`, it has to be ensured
    * that there is _at least_ each one comma and one expression in there, but the comma may be on either side and be
    * preceded by any number of further commas, like `(,,,a)`.
    *
    * The final `repeat` is simpler, it just has to ensure that no two `_exp`s can be successive, but this encoding
    * means that the optional `_exp` after `(5,)` needs to be included in the `choice`, otherwise a simple pair
    * would be impossible.
    */
  _exp_tuple: $ => tuple_parens($, extensions, $._exp_tuple_elems),

  // ------------------------------------------------------------------------
  // lists
  // ------------------------------------------------------------------------

  _exp_unboxed_sum: $ => unboxed($, unboxed_sum(field('element', $._exp))),

  _exp_list: $ => brackets($, sep1(',', field('element', $._exp))),

  _exp_arithmetic_sequence: $ => brackets(
    $,
    field('from', $._exp),
    optional(seq(',', field('step', $._exp))),
    $._dotdot,
    optional(field('to', $._exp)),
  ),

  /**
   * `TransformListComp`, group style.
   *
   * Inlining `_exp` here is necessary to avoid a conflict.
   */
  group: $ => seq(
    'then',
    'group',
    optional(seq('by', field('key', choice(alias($._exp_signature, $.signature), $.expression)))),
    'using',
    field('classifier', $._exp),
  ),

  /**
   * `TransformListComp`, simple transformation style.
   */
  transform: $ => seq(
    'then',
    field('transformation', $._exp),
    optional(seq('by', field('key', $._exp))),
  ),

  qualifier: $ => choice(
    $.generator,
    $.let,
    $.transform,
    $.group,
    alias($._exp, $.boolean),
  ),

  qualifiers: $ => seq(sep1(',', field('qualifier', $.qualifier))),

  _exp_list_comprehension: $ => brackets(
    $,
    field('expression', $._exp),
    repeat1(seq('|', field('qualifiers', $.qualifiers))),
  ),

  // ------------------------------------------------------------------------
  // greedy block args
  // ------------------------------------------------------------------------

  _exp_lambda: $ => seq(
    '\\',
    field('patterns', $.patterns),
    optional($._phantom_arrow),
    $._arrow,
    field('expression', $._exp),
  ),

  _exp_proc: $ => seq(
    alias($._proc_keyword, 'proc'),
    field('pattern', $.pattern_operand),
    optional($._phantom_arrow),
    $._arrow,
    field('command', $._exp),
  ),

  _exp_let_in: $ => seq($._let, optional($._phantom_in), 'in', field('expression', $._exp)),

  _exp_conditional: $ => seq(
    'if',
    $._cmd_condition_start,
    field('if', $._exp),
    repeat(';'),
    'then',
    field('then', $._exp),
    repeat(';'),
    alias($._cond_else, 'else'),
    field('else', $._exp),
  ),

  /**
   * These block arguments don't end in a layout, so they all range over all following block arguments and will
   * therefore always be the last argument in an application or infix chain.
   * They also pull a trailing type annotation into their body.
   */
  _exp_greedy: $ => choice(
    alias($._exp_lambda, $.lambda),
    ...(extensions ? [alias($._exp_proc, $.proc)] : []),
    alias($._exp_let_in, $.let_in),
    alias($._exp_conditional, $.conditional),
  ),

  // ------------------------------------------------------------------------
  // do
  // ------------------------------------------------------------------------

  _exp_statement: $ => $._exp,

  statement: $ => choice(
    alias($._exp_statement, $.exp),
    alias($.generator, $.bind),
    $.let,
    ...(extensions ? [$.rec] : []),
  ),

  _statements: $ => layout_sort($, $._cmd_layout_start_do, field('statement', $.statement)),

  rec: $ => seq(alias($._rec_keyword, 'rec'), $._statements),

  _do_keyword: _ => extensions ? choice('mdo', 'do') : 'do',

  do_module: $ => field('qualified_do', qualified($, $._do_keyword)),

  _do: $ => choice(
    $.do_module,
    $._do_keyword
  ),

  _exp_do: $ => seq($._do, $._statements),

  // ------------------------------------------------------------------------
  // case
  // ------------------------------------------------------------------------

  match: $ => seq(
    $._guards,
    $._arrow,
    $._cmd_texp_end,
    field('expression', $._exp),
  ),

  _simple_match: $ => seq(optional($._phantom_arrow), $._arrow, optional($._cmd_body_start), field('expression', $._exp)),

  _matches: $ => field('match', choice(
    alias($._simple_match, $.match),
    repeat1($.match),
  )),

  alternative: $ => seq(
    field('pattern', $._pat),
    $._matches,
    optional(field('binds', $.where_clause)),
  ),

  _nalt: $ => seq(
    field('patterns', $.patterns),
    $._matches,
    optional(field('binds', $.where_clause)),
  ),

  alternatives: $ => layout_sort($, $._cmd_layout_start_case, field('alternative', $.alternative)),
  _nalts: $ => layout_sort($, $._cmd_layout_start_case, field('alternative', alias($._nalt, $.alternative))),

  _exp_case: $ => seq('case', $._cmd_condition_start, $._exp, alias($._cond_of, 'of'), optional(field('alternatives', $.alternatives))),

  _exp_lambda_case: $ => seq(
    '\\',
    'case',
    optional(field('alternatives', $.alternatives)),
  ),

  /**
   * alternatives are not optional in a `\cases` expression, but we're lenient.
   */
  _exp_lambda_cases: $ => seq(
    '\\',
    'cases',
    optional(field('alternatives', alias($._nalts, $.alternatives))),
  ),

  _exp_multi_way_if: $ => seq(
    'if',
    $._cmd_layout_start_if,
    repeat(field('match', $.match)),
    $._cond_layout_end,
  ),

  // ------------------------------------------------------------------------
  // record
  // ------------------------------------------------------------------------

  field_update: $ => choice(
    alias('..', $.wildcard),
    seq(
      field('field', $._field_spec),
      optional(seq('=', field('expression', $._exp)))
    ),
  ),

  _exp_record: $ => prec('record', seq(
    field('expression', $.expression_operand),
    braces($, sep(',', field('field', $.field_update)))),
  ),

  _exp_projection_selector: $ => parens(
    $,
    $._any_prefix_dot,
    field('field', $.variable),
    repeat(seq($._tight_dot, field('field', $.variable))),
  ),

  _exp_projection: $ => seq(
    prec('projection', seq(
      field('expression', $.expression_operand),
      $._tight_dot,
    )),
    field('field', alias($._varid_field_name, $.field_name)),
  ),

  // ------------------------------------------------------------------------
  // application
  // ------------------------------------------------------------------------

  explicit_type: $ => parens($, 'type', field('type', $.type)),

  _exp_apply: $ => prec.left('apply', seq(
    field('function', $.expression_operand),
    field('argument', choice(
      $.expression_operand,
      alias($._at_type, $.type_application),
      $.explicit_type,
    )),
  )),

  // ------------------------------------------------------------------------
  // operators
  // ------------------------------------------------------------------------

  _exp_op: $ => choice(
    $._sym,
    $._op_ticked,
    alias($._prefix_dot, $.operator),
  ),

  _exp_section_left: $ => parens(
    $,
    field('left_operand', $.expression),
    choice(
      field('operator', choice(
        alias($._section_varsym, $.operator),
        alias($._parenthesized_star, $.operator),
        alias($._section_consym, $.constructor_operator),
      )),
      seq(
        $._cond_left_section_op,
        field('operator', choice(
          alias($._linear_arrow, $.operator),
          $._operator_minus,
          $._op_ticked,
          $._qsym,
        )),
      ),
    ),
  ),

  _exp_section_right: $ => parens(
    $,
    choice(
      alias($._operator_qual_dot_head, $.operator),
      $._ops,
    ),
    field('right_operand', $.expression),
  ),

  prefix_negation: _ => '-',

  _exp_infix_operator: $ => seq(
    field('operator', choice(
      seq($._cond_minus, $._operator_minus),
      $._exp_op,
      seq($._cond_qualified_op, $._qsym),
    )),
  ),

  _exp_chain_operand: $ => seq(
    repeat(field('prefix_operator', $.prefix_negation)),
    field('operand', $.expression_operand),
  ),

  _exp_operator_chain: $ => prec.right('infix', choice(
    seq(
      repeat1(field('prefix_operator', $.prefix_negation)),
      field('operand', $.expression_operand),
      repeat(prec.right('infix', seq($._exp_infix_operator, $._exp_chain_operand))),
    ),
    seq(
      field('operand', $.expression_operand),
      repeat1(prec.right('infix', seq($._exp_infix_operator, $._exp_chain_operand))),
    ),
  )),

  // ------------------------------------------------------------------------
  // top level
  // ------------------------------------------------------------------------

  expression_operand: $ => choice(
    alias($._exp_apply, $.apply),
    alias($._exp_record, $.record),
    ...(extensions ? [alias($._exp_projection, $.projection)] : []),
    ...(extensions ? [alias($._exp_unboxed_sum, $.unboxed_sum)] : []),
    alias($._exp_arithmetic_sequence, $.arithmetic_sequence),
    alias($._exp_list_comprehension, $.list_comprehension),
    ...(extensions ? [alias($._exp_projection_selector, $.projection_selector)] : []),
    ...(extensions ? [alias($._exp_quote, $.quote)] : []),
    ...(extensions ? [alias($._exp_typed_quote, $.typed_quote)] : []),
    ...(extensions ? [alias($._exp_th_quoted_name, $.th_quoted_name)] : []),
    alias($._exp_lambda_case, $.lambda_case),
    alias($._exp_lambda_cases, $.lambda_cases),
    alias($._exp_do, $.do),
    alias($._exp_parens, $.parens),
    ...(extensions ? [alias($._exp_arrow_form, $.arrow_form)] : []),
    alias($._exp_tuple, $.tuple),
    alias($._exp_list, $.list),
    // Not using a name like "empty list" here because it's only really special in types.
    alias($._plist, $.list),
    alias($._exp_section_left, $.left_section),
    alias($._exp_section_right, $.right_section),
    $._exp_greedy,
    alias($._exp_case, $.case),
    alias($._exp_multi_way_if, $.multi_way_if),
    $._exp_name,
    alias($._exp_typed_hole, $.typed_hole),
    $._universal,
  ),

  expression: $ => choice(
    alias($._exp_operator_chain, $.operator_chain),
    $.expression_operand,
  ),

  _exp_signature: $ => prec.right('annotated', seq(
    field('expression', $.expression),
    $._type_annotation,
  )),

  _exp: $ => choice(
    alias($._exp_signature, $.signature),
    // Right-associative means that the reduction of `expression` to `_exp` loses against any shift.
    prec.right($.expression),
  ),

})
