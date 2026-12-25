module.exports = {

  inline: $ => [
    $.expression,
    $.pattern,
    $.type,


    // ------------------------------------------------
    // variable
    // ------------------------------------------------

    $._var,
    $._vars,
    $._varids,
    $._varids_ticked,
    $._varop,

    // ------------------------------------------------
    // constructor
    // ------------------------------------------------

    $._constructor,
    $._con,
    $._qcon,
    $._cons,
    $._conids,
    $._conids_ticked,
    $._conop,
    $._op_ticked,
    $._modid,

    // ------------------------------------------------
    // operator
    // ------------------------------------------------

    $._qvarsym,
    $._qconsym,
    $._sym,
    $._pqsym,
    $._any_prefix_dot,
    $._any_tight_dot,

    // ------------------------------------------------
    // expression
    // ------------------------------------------------

    $._exp_chain_operand,
    $._exp_name,
    $._exp_typed_hole,
    $._exp_greedy,

    // ------------------------------------------------
    // pattern
    // ------------------------------------------------

    $._pat_apply_arg,
    $._pat_name,
    $._pat_texp,
    $._pat_wildcard,

    // ------------------------------------------------
    // type
    // ------------------------------------------------

    $._tyconid,
    $._tyconids,
    $._tycon,
    $._qtycon,
    $._tycons,
    $._tyconops,
    $._tyops,

    $._type_name,
    $._type_apply_arg,
    $._parameter_type,
    $._field_type,
    $._type_head,
    $._type_annotation,
    $._kind_annotation,

    // ------------------------------------------------
    // literal
    // ------------------------------------------------

    $._number,
    $._stringly,
    $._universal,

    // ------------------------------------------------
    // decl
    // ------------------------------------------------

    $._function_head_patterns,
    $._function_head,

    // ------------------------------------------------
    // rules whose states are fewer or compress better when inlined
    // ------------------------------------------------

    $._layout_end,
    $._unboxed_close,
    $._colon2,
    $._forall_end,
    $._guards,
    $._sym_prefix,
    $._qvarid,
  ],

}
