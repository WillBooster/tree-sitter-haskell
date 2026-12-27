import path from 'node:path';

import { Language, Parser } from '@willbooster/web-tree-sitter';
import { expect, test } from 'vitest';

import { currentWasmPath } from '../helpers/generationInputs.js';

const Root = path.join(import.meta.dirname, '../..');
await Parser.init();
const parser = new Parser();
parser.setLanguage(await Language.load(currentWasmPath(Root)));

test('parses a file with an error on each line in linear time', { timeout: 60_000 }, () => {
  const line = '= a\n';
  const small = line.repeat(2000);
  const large = line.repeat(20_000);
  expectLinearTime(small, large, 18);
});

test.each([' + ', ' {- c -} '])(
  'parses a long line separated by %j in linear time',
  { timeout: 60_000 },
  (separator) => {
    const source = (size: number): string =>
      `f = [ ${Array.from({ length: size }, (_, index) => `a${index}`).join(separator)} ]\n`;
    const small = source(8000);
    const large = source(32_000);
    const tree = parser.parse(large)!;
    expect(tree.rootNode.hasError).toBe(false);
    expect(tree.rootNode.descendantsOfType('variable')).toHaveLength(32_001);
    tree.delete();
    expectLinearTime(small, large, 9, false);
  }
);

test('parses uniformly nested do blocks in linear time', { timeout: 60_000 }, () => {
  const small = nestedDo(8000);
  const tree = parser.parse(small)!;
  const expression = tree.rootNode
    .childForFieldName('declarations')
    ?.firstNamedChild?.childForFieldName('match')
    ?.childForFieldName('expression');
  expect(expression?.childrenForFieldName('statement').at(-1)?.text).toBe('y');
  tree.delete();
  expectLinearTime(small, nestedDo(32_000), 9, false);
});

test.each(['class (', 'data (', 'newtype ('])(
  'recovers from repeated %j in linear time',
  { timeout: 60_000 },
  (keyword) => {
    expectLinearTime(keyword.repeat(1000), keyword.repeat(4000), 9);
  }
);

test('parses repeated unterminated macro-call comments in linear time', { timeout: 60_000 }, () => {
  const prefix = '#define import(x) x\nvalue=1\n';
  expectLinearTime(prefix + 'import /* a\n'.repeat(500), prefix + 'import /* a\n'.repeat(2000), 9);
});

// Nested recovery costs much more per line, so those cases use fewer repetitions.
test.each<[string, number]>([
  ['v = let { x = 1 in x;\n', 500],
  ['v=let {x=1 in x;\nvalue = let { x = 1 in x;\n', 500],
  ['v = (R { x = 1\n', 500],
  ['v = (let { x = 1 in x);\n', 150],
  ['v = [let { x = 1 in x];\n', 150],
  ['v = ((let { x = let { y = 1 in y in x));\n', 150],
  ['v = (((let { x = let { y = let { z = 1 in z in y in x)));\n', 150],
  ['v = [[let { x = let { y = 1 in y in x]];\n', 150],
  ['v = (let { x = (let { y = ((let { z = 1 in z)) in y) in x);\n', 150],
  ['v = [let { x = [let { y = [[let { z = 1 in z]] in y] in x];\n', 150],
])('parses malformed explicit lets in linear time: %j', { timeout: 60_000 }, (line, repetitions) => {
  expectLinearTime(line.repeat(repetitions), line.repeat(repetitions * 10), 18);
});

function nestedDo(depth: number): string {
  return `result = ${'do '.repeat(depth)}x\n            y\nafter = 1\n`;
}

function expectLinearTime(small: string, large: string, maxRatio: number, expectedError = true): void {
  parseCpuTime(large, expectedError);
  const samples = [];
  let passing = 0;
  // Pair adjacent samples so separate minima cannot mix Wasm compilation tiers.
  for (let run = 0; run < 5 && passing < 3; run++) {
    const smallTime = sampleCpuTime(small, expectedError);
    const largeTime = sampleCpuTime(large, expectedError);
    const ratio = largeTime / smallTime;
    samples.push({ smallTime, largeTime, ratio });
    if (ratio < maxRatio) passing++;
  }
  expect(passing, `parse CPU microseconds: ${JSON.stringify(samples)}`).toBe(3);
}

function sampleCpuTime(source: string, expectedError: boolean): number {
  // A single parse can register zero on systems where the thread CPU clock advances in 4 ms ticks.
  let elapsed = 0;
  let parses = 0;
  do {
    elapsed += parseCpuTime(source, expectedError);
    parses++;
  } while (elapsed < 20_000);
  return elapsed / parses;
}

function parseCpuTime(source: string, expectedError = true): number {
  // Wall time includes other tests, and process CPU time includes background Wasm compilation and garbage collection.
  const start = process.threadCpuUsage();
  const tree = parser.parse(source);
  const { system, user } = process.threadCpuUsage(start);
  if (!tree) throw new Error('The parser returned no tree');
  const { hasError } = tree.rootNode;
  tree.delete();
  expect(hasError).toBe(expectedError);
  return system + user;
}
