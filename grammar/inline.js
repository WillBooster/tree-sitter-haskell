module.exports = {
  inline: $ => [
    $.expression,
    $.pattern,
    $.type,

    $._var,
    $._vars,
    $._varids,
    $._varids_ticked,
    $._varop,

    $._constructor,
    $._con,
    $._qcon,
    $._cons,
    $._conids,
    $._conids_ticked,
    $._conop,
    $._op_ticked,
    $._modid,

    $._qvarsym,
    $._qconsym,
    $._sym,
    $._pqsym,
    $._any_prefix_dot,
    $._any_tight_dot,

    $._exp_chain_operand,
    $._exp_name,
    $._exp_typed_hole,
    $._exp_greedy,

    $._pat_apply_arg,
    $._pat_name,
    $._pat_texp,
    $._pat_wildcard,

    $._tyconid,
    $._tyconids,
    $._tycon,
    $._qtycon,
    $._tycons,
    $._tyconops,
    $._tyops,
    $._infix_tyconops,

    $._type_name,
    $._type_apply_arg,
    $._parameter_type,
    $._field_type,
    $._type_head,
    $._type_annotation,

    $._number,
    $._stringly,
    $._universal,

    $._function_head_patterns,
    $._function_head,

    $._layout_end,
    $._unboxed_close,
    $._colon2,
    $._arrow,
    $._sym_prefix,
  ],
}
