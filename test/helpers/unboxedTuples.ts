import type { Node } from '@willbooster/web-tree-sitter';

/** Unboxed tuples share the boxed node types and differ only in their delimiter tokens. */
export function unboxedTuples(root: Node): Node[] {
  return root
    .descendantsOfType(['tuple', 'parens', 'unit', 'prefix_tuple'])
    .filter((node): node is Node => node?.child(1)?.type.startsWith('#') === true);
}
