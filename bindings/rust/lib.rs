//! This crate provides Haskell language support for the [tree-sitter] parsing library.
//!
//! The parsers use ABI `0x57420017` and require [`willbooster-tree-sitter`] version 60.0.3 or later.
//! Upstream's `tree-sitter` crate rejects this ABI with a `LanguageError`.
//!
//! Typically, you will use the [`LANGUAGE`] constant to add this language to a
//! tree-sitter [`Parser`], and then use the parser to parse some code:
//!
//! ```
//! let code = r#"
//! main = putStrLn "Hello World!"
//! "#;
//! let mut parser = tree_sitter::Parser::new();
//! let language = tree_sitter_haskell::LANGUAGE;
//! parser
//!     .set_language(&language.into())
//!     .expect("Error loading Haskell parser");
//! let tree = parser.parse(code).unwrap();
//! assert!(!tree.root_node().has_error());
//! ```
//!
//! [`Parser`]: https://docs.rs/willbooster-tree-sitter/60.0.3/tree_sitter/struct.Parser.html
//! [tree-sitter]: https://tree-sitter.github.io/
//! [`willbooster-tree-sitter`]: https://crates.io/crates/willbooster-tree-sitter

use tree_sitter_language::LanguageFn;

unsafe extern "C" {
    fn tree_sitter_haskell() -> *const ();
    fn tree_sitter_hsc() -> *const ();
    fn tree_sitter_haskell_ghc2021() -> *const ();
}

/// The tree-sitter [`LanguageFn`] for this grammar.
pub const LANGUAGE: LanguageFn = unsafe { LanguageFn::from_raw(tree_sitter_haskell) };

/// The hsc2hs dialect for `.hsc` files, including C directives and doubled hash escapes.
pub const HSC_LANGUAGE: LanguageFn = unsafe { LanguageFn::from_raw(tree_sitter_hsc) };

/// The node schema of the hsc2hs dialect.
pub const HSC_NODE_TYPES: &str = include_str!("../../hsc/src/node-types.json");

/// GHC2021 lexical syntax without TH, record-dot, recursive-do or pattern-synonym keywords.
pub const GHC2021_LANGUAGE: LanguageFn =
    unsafe { LanguageFn::from_raw(tree_sitter_haskell_ghc2021) };

/// The node schema of the GHC2021 lexical variant.
pub const GHC2021_NODE_TYPES: &str = include_str!("../../ghc2021/src/node-types.json");

/// The content of the [`node-types.json`] file for this grammar.
///
/// [`node-types.json`]: https://tree-sitter.github.io/tree-sitter/using-parsers/6-static-node-types
pub const NODE_TYPES: &str = include_str!("../../src/node-types.json");

#[cfg(test)]
mod tests {
    #[test]
    fn parses_published_language_entry_points() {
        let mut parser = tree_sitter::Parser::new();
        parser.set_language(&super::LANGUAGE.into()).unwrap();
        let ordinary = parser.parse("main = putStrLn \"Hello\"\n").unwrap();
        assert!(!ordinary.root_node().has_error());

        parser.set_language(&super::HSC_LANGUAGE.into()).unwrap();
        let source = "value = #{const (1 + sizeof(\"}\"))}\nfollowing = 1\n";
        let tree = parser.parse(source).unwrap();
        assert!(!tree.root_node().has_error());
        let mut pending = vec![tree.root_node()];
        let mut directives = Vec::new();
        let mut bindings = Vec::new();
        while let Some(node) = pending.pop() {
            if node.kind() == "hsc" {
                let name = node.child_by_field_name("name").unwrap();
                let body = node.child_by_field_name("body").unwrap();
                directives.push((
                    name.utf8_text(source.as_bytes()).unwrap(),
                    body.utf8_text(source.as_bytes()).unwrap(),
                ));
            }
            if node.kind() == "bind" {
                bindings.push(
                    node.child_by_field_name("name")
                        .unwrap()
                        .utf8_text(source.as_bytes())
                        .unwrap(),
                );
            }
            pending.extend(node.named_children(&mut node.walk()));
        }
        assert_eq!(directives, [("const", " (1 + sizeof(\"}\"))")]);
        assert_eq!(bindings, ["following", "value"]);
        parser
            .set_language(&super::GHC2021_LANGUAGE.into())
            .unwrap();
        let ordinary_operators = parser
            .parse("pattern = 1\nmain = print$sum [x|x<-[1..3]]\n")
            .unwrap();
        assert!(!ordinary_operators.root_node().has_error());
    }
}
