module.exports = {

  // ------------------------------------------------------------------------
  // context
  // ------------------------------------------------------------------------

  /**
   * Implicit parameters have an annotation with \`::\` but bind tighter than \`_type_signature\`, with the same precedence
   * as foralls, contexts and arrows.
   *
   * > A => ?a :: A   | associates as |   A => (?a :: A)
   * > ?a :: A -> A   | associates as |   ?a :: (A -> A)
   */
  implicit_parameter: $ => prec.right(seq(field('name', $.implicit_variable), $._type_annotation)),

  /**
   * Constraints are parsed as types.
   */
  _context_constraint: $ => prec(1, field('context', choice($.type, $.implicit_parameter))),

  /**
   * In declarations, the scanner decides whether a context precedes the head, which starts with the same tokens.
   */
  context: $ => prec('qtype-single', seq(
    $._cond_context,
    $._context_constraint,
    field('arrow', $._carrow),
  )),

}
