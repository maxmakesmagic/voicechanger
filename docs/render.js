// Run the C++ processors outside the UI thread. The page sends one recording
// and requests voices in listening order, one at a time.
import { Voices } from './voices.js';

let engine, samples;

self.onmessage = async ({ data }) => {
  try {
    if (data.module) {
      engine = Voices.load(data.module);
      return;
    }
    if (data.samples) {
      samples = data.samples;
      return;
    }
    const channels = (await engine).render(data.index, samples);
    self.postMessage(channels, channels.map(channel => channel.buffer));
  } catch (error) {
    self.postMessage({ error: error.message });
  }
};
