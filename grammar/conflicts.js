module.exports = {

  conflicts: $ => [
    // GHC DisambECP (notes Ambiguous syntactic categories, PatBuilder and Declaration/signature overlap)
    // disambiguates expressions, patterns and declaration heads after parsing; these alternatives must remain
    // available until following syntax determines their role, including for top-level expression splices.
    [$.expression_operand, $.pattern_operand],
    [$.prefix_negation, $._pat_negation],
    [$._type_apply, $._type_infix_chain],
    [$._type_infix_chain],
    [$.expression_operand, $._function_name],
    [$.expression_operand, $._pat_head],
  ],

}
