import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';

export function currentWasmPath(root: string, language: 'haskell' | 'hsc' | 'haskell_ghc2021' = 'haskell'): string {
  const wasmPath = path.join(root, `tree-sitter-${language}.wasm`);
  const filesIn = (directory: string): string[] =>
    fs.readdirSync(path.join(root, directory)).map((name) => `${directory}/${name}`);
  const sources = [
    'tree-sitter.json',
    'grammar.js',
    ...filesIn('grammar'),
    'src/parser.c',
    'src/scanner.c',
    'src/unicode.h',
    ...filesIn('src/tree_sitter'),
    ...(language === 'haskell_ghc2021'
      ? ['ghc2021/grammar.js', 'ghc2021/src/parser.c', 'ghc2021/src/scanner.c', ...filesIn('ghc2021/src/tree_sitter')]
      : []),
    ...(language === 'hsc'
      ? ['hsc/grammar.js', 'hsc/src/parser.c', 'hsc/src/scanner.c', ...filesIn('hsc/src/tree_sitter')]
      : []),
  ].map((name) => fs.statSync(path.join(root, name)).mtimeMs);
  assert.ok(
    Math.max(...sources) <= fs.statSync(wasmPath).mtimeMs,
    'generation inputs or src/ changed after the Wasm build was built; run `bun run build/ci`'
  );
  return wasmPath;
}
