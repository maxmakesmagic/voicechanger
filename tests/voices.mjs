// Pass the generated site directory. Compare the same input on both renderers.
import assert from 'node:assert/strict';
import { readFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

const site = process.argv[2] ?? 'build/site';
const read = name => readFileSync(join(site, name));
const { Voices, wav } = await import(pathToFileURL(join(site, 'voices.js')));
const modules = readdirSync(site).filter(name => /^voices-.*\.wasm$/.test(name));
assert.equal(modules.length, 1);
const renderer = await Voices.load(read(modules[0]));
const catalogue = JSON.parse(read('voices.json'));
const source = read(catalogue.source);
const input = new Int16Array(source.buffer, source.byteOffset + 44, source.readUInt32LE(40) / 2);
const encode = async channels => Buffer.from(await wav(channels).arrayBuffer());
assert.deepEqual(await encode([input]), source, 'passthrough');

const voices = catalogue.voices.filter(voice => voice.id !== 'passthrough');
for (const [i, voice] of voices.entries()) {
  const expected = read(voice.preview);
  const channels = renderer.render(i, input);
  const actual = await encode(channels);
  assert.equal(actual.length, expected.length, voice.id + ' WAV length');
  assert.deepEqual(actual.subarray(0, 44), expected.subarray(0, 44), voice.id + ' WAV header');
  assert.deepEqual(renderer.render(i, input), channels, voice.id + ' reset');

  // Floating point implementations can differ. Measure the accumulated error
  // across all channels and flag any new clipped peaks.
  let signal = 0, noise = 0, clipped = 0;
  for (let offset = 44; offset < expected.length; offset += 2) {
    const native = expected.readInt16LE(offset);
    const browser = actual.readInt16LE(offset);
    signal += native ** 2;
    noise += (native - browser) ** 2;
    if (browser === -32768 || browser === 32767) clipped++;
    if (native === -32768 || native === 32767) clipped--;
  }
  const snr = 10 * Math.log10(signal / noise);
  const accuracy = noise ? snr.toFixed(1) + ' dB' : 'exact match';
  console.log(voice.id, channels.length, 'channels,', channels[0].length, 'frames,', accuracy);
  assert.ok(clipped <= 0, voice.id + ' introduced clipping');
  assert.ok(snr > 60, voice.id + ' differs from desktop audio');
}
