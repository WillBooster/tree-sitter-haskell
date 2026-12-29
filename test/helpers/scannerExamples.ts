const depths = [125, 126, 127, 128, 256, 1024];
export const languages = ['haskell', 'hsc'] as const;
export const examples = [
  ...depths.map((depth) => ({ label: `constructor pattern ${depth}`, source: patternSource(depth) })),
  ...[128, 256].flatMap((depth) => [
    { label: `implicit layouts ${depth}`, source: layoutSource(depth) },
    { label: `alternating braces and parentheses ${depth}`, source: bracedSource(depth) },
  ]),
  ...[384, 512, 1024].map((depth) => ({
    label: `alternating braces and parentheses ${depth}`,
    source: bracedSource(depth),
  })),
];

function patternSource(depth: number): string {
  return `(${'Box ('.repeat(depth)}deep${')'.repeat(depth)}) = value\nfollowing = 1\n`;
}

export function layoutSource(depth: number, value = 'deep'): string {
  return (
    'value =\n' +
    Array.from({ length: depth }, (_, index) => `${' '.repeat(index * 8 + 2)}let x =\n`).join('') +
    `${' '.repeat(depth * 8 + 2)}${value}\n` +
    Array.from({ length: depth }, (_, index) => `${' '.repeat((depth - index - 1) * 8 + 2)}in x\n`).join('') +
    'following = 1\n'
  );
}

function bracedSource(depth: number): string {
  return `value = (${'let { x = ('.repeat(depth)}deep${') } in x'.repeat(depth)})\nfollowing = 1\n`;
}
