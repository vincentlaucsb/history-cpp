import { readFileSync, writeFileSync } from 'node:fs';
import assert from 'node:assert/strict';
const text = (file) => readFileSync(file, 'utf8').replaceAll('\r', '');
const examples = [...text('README.md').matchAll(/```(cpp|ts)\n([\s\S]*?)\n```/g)];
assert.equal(examples.length, 9);
for (const [, lang, source] of examples) {
  if (source.startsWith('#include')) writeFileSync(process.argv[2] + '/readme.cpp', source);
  else
    assert(
      text(source.includes('CSVReader') ? 'tests/public/streams.cpp' : lang === 'cpp' ? 'tests/public/native.cpp' : 'tests/public/consumer.ts').includes(
        source,
      ),
      source,
    );
}
