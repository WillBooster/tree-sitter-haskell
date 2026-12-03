module.exports = {

  precedences: $ => [

    // ------------------------------------------------
    // associativity of expressions, patterns and types
    // ------------------------------------------------

    [
      'projection',
      'record',
      'prefix',
      'apply',
      'infix',
      'implicit',
      'fun',
      'annotated',
      $.quantified_type,
    ],

    // ------------------------------------------------
    // negation
    // ------------------------------------------------

    [
      $._pat_negation,
      $.literal,
    ],

    // ------------------------------------------------
    // function vs bind
    // ------------------------------------------------

    [
      'bind',
      'pat-name',
    ],

    // ------------------------------------------------
    // qualified names
    // ------------------------------------------------

    // A constructor followed by another pattern is an argument, not the head of a nested application.
    [
      'pat-con',
      'pat-head',
    ],

    // ------------------------------------------------
    // types and constraints
    // ------------------------------------------------

    [
      $.operator,
      $._type_star,
    ],

    [
      $._type_wildcard,
      $._type_param_wildcard,
    ],

    [
      $._constructor_ticked,
      $._tycon_ticked,
    ],

    [
      'qtype-single',
      'qtype-curried',
    ],

    // ------------------------------------------------
    // misc
    // ------------------------------------------------

    /**
     * > f A a a = a
     * > data A = A Int Int
     *
     * This should not be parsed as constructor application, but separate patterns.
     */
    [
      'patterns',
      'apply',
    ],

  ],

}
