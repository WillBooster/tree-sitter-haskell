const haskell = require('../grammar.js')
const expressions = require('../grammar/exp.js')
const modules = require('../grammar/module.js')
const literal = require('../grammar/literal.js')
const lexeme = require('../grammar/lexeme.js')
const data = require('../grammar/data.js')
const declarations = require('../grammar/decl.js')
const patterns = require('../grammar/pat.js')
const types = require('../grammar/type.js')

module.exports = grammar(haskell, {
  name: 'haskell_ghc2021',
  rules: {
    ...expressions(false),
    ...modules(false),
    ...literal(false),
    ...lexeme('#', false),
    ...data(false),
    ...declarations(false),
    ...patterns(false),
    ...types(false),
    _universal: $ => choice($.literal, $.unit, $.prefix_tuple),
  },
})
