import path from 'node:path';

import { Language, Parser } from '@willbooster/web-tree-sitter';
import { expect, test } from 'vitest';

import { currentWasmPath } from '../helpers/generationInputs.js';
import { examples, languages } from '../helpers/scannerExamples.js';

const root = path.join(import.meta.dirname, '../..');

await Parser.init();
const grammars = await Promise.all(
  languages.map(async (name) => ({ name, language: await Language.load(currentWasmPath(root, name)) }))
);

test.each(grammars.flatMap((grammar) => examples.map((example) => ({ ...example, ...grammar }))))(
  'preserves $name $label and later declarations in Wasm',
  ({ label, source, language }) => {
    const parser = new Parser().setLanguage(language);
    try {
      const tree = parser.parse(source)!;
      try {
        expect(tree.rootNode.hasError, label).toBe(false);
        const following = tree.rootNode.childForFieldName('declarations')?.lastNamedChild;
        const followingRow = source.split('\n').length - 2;
        expect([following?.text, following?.startPosition, following?.endPosition]).toEqual([
          'following = 1',
          { row: followingRow, column: 0 },
          { row: followingRow, column: 13 },
        ]);
      } finally {
        tree.delete();
      }
      const deeper = parser.parse(source.replace('deep', `${'Box ('.repeat(4)}deeper${')'.repeat(4)}`))!;
      try {
        expect(deeper.rootNode.hasError, `${label}, deeper`).toBe(false);
      } finally {
        deeper.delete();
      }
    } finally {
      parser.delete();
    }
  },
  30_000
);
