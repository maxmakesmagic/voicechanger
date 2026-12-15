// The desktop renderer and Teensy process 128 frames at a time at 44.1 kHz.
const blockSize = 128;
const sampleRate = 44100;
const quiet = sampleRate / 10;

export class Voices {
  static async load(bytes) {
    const { instance } = await WebAssembly.instantiate(bytes);
    instance.exports._initialize?.();
    return new Voices(instance.exports);
  }

  constructor(engine) {
    this.engine = engine;
  }

  // Render one mono PCM16 take. Each channel gets its own array for Web Audio.
  // The index follows voices.json with passthrough omitted.
  render(index, input) {
    const engine = this.engine;
    const pointer = engine.reset(index);
    const trim = engine.trim();
    const tail = engine.tail();
    const sustain = engine.sustains();
    let count = input.length + tail;
    const blocks = Array.from({ length: engine.channels() }, (_, ch) =>
      new Int16Array(engine.memory.buffer, pointer + ch * blockSize * 2, blockSize));
    let output = blocks.map(() => new Int16Array(count + blockSize));

    for (let start = -trim; start < count; start += blockSize) {
      const source = start + trim;
      if (source + blockSize > input.length) blocks[0].fill(0);
      blocks[0].set(input.subarray(source, source + blockSize));
      engine.process();
      if (start < 0) continue;
      output.forEach((channel, ch) => channel.set(blocks[ch], start));

      // Like the desktop renderer, give delayed replies at least two seconds.
      // Extend the tail until the last 100 ms of complete blocks are silent.
      const end = start + blockSize;
      if (tail && !sustain && end >= count &&
          output.some(channel => channel.subarray(end - quiet, end).some(sample => sample !== 0))) {
        if (count - input.length >= 60 * sampleRate) {
          throw new Error('The voice did not fall silent after one minute.');
        }
        count += quiet;
        if (count + blockSize > output[0].length) {
          output = output.map(channel => {
            const longer = new Int16Array(count + sampleRate + blockSize);
            longer.set(channel);
            return longer;
          });
        }
      }
    }
    // A frozen vowel never decays on its own. Fade the last two blocks.
    if (sustain) {
      const fade = 2 * blockSize;
      for (const channel of output) {
        for (let i = 0; i < fade; i++) {
          const frame = count - 1 - i;
          channel[frame] = channel[frame] * i / (fade - 1);
        }
      }
    }
    return output.map(channel => channel.subarray(0, count));
  }
}

// Encode mono or stereo PCM16 as a WAV file for playback or download.
export function wav(channels) {
  const bytesPerFrame = channels.length * 2;
  const dataSize = channels[0].length * bytesPerFrame;
  const buffer = new ArrayBuffer(44 + dataSize);
  const view = new DataView(buffer);
  const text = new TextEncoder();
  const header = new Uint8Array(buffer, 0, 44);
  header.set(text.encode('RIFF'), 0);
  view.setUint32(4, 36 + dataSize, true);
  header.set(text.encode('WAVEfmt '), 8);
  view.setUint32(16, 16, true);
  view.setUint16(20, 1, true);
  view.setUint16(22, channels.length, true);
  view.setUint32(24, sampleRate, true);
  view.setUint32(28, sampleRate * bytesPerFrame, true);
  view.setUint16(32, bytesPerFrame, true);
  view.setUint16(34, 16, true);
  header.set(text.encode('data'), 36);
  view.setUint32(40, dataSize, true);
  for (let i = 0, offset = 44; i < channels[0].length; i++) {
    for (const channel of channels) {
      view.setInt16(offset, channel[i], true);
      offset += 2;
    }
  }
  return new Blob([buffer], { type: 'audio/wav' });
}
