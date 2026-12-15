import { wav } from './voices.js';

const player = document.getElementById('player');
const sections = Array.from(document.querySelectorAll('main section'));
const choices = Array.from(player.querySelectorAll('input[name=voice]'));
const play = document.getElementById('play');
const seek = document.getElementById('seek');
const time = document.getElementById('time');
const record = document.getElementById('record');
const restore = document.getElementById('restore');
const status = document.getElementById('status');
const hint = status.textContent;
const sampleRate = 44100;
const clock = t => Math.floor(t / 60) + ':' + String(Math.floor(t % 60)).padStart(2, '0');

// Switch buffers on the same audio clock. A short crossfade avoids a click
// when the two voices have different sample values at the switch point.
class Player {
  position() {
    return this.node ? this.context.currentTime - this.started : this.offset;
  }

  display() {
    const elapsed = Math.max(0, this.position());
    seek.value = elapsed;
    time.textContent = clock(elapsed) + ' / ' + clock(this.buffer.duration);
    if (this.node) this.frame = requestAnimationFrame(() => this.display());
  }

  stop(offset = this.position()) {
    if (this.node) {
      this.node.onended = null;
      const now = this.context.currentTime;
      const value = this.gain.gain.value;
      this.gain.gain.cancelScheduledValues(now);
      this.gain.gain.setValueAtTime(value, now);
      this.gain.gain.linearRampToValueAtTime(0, now + .015);
      this.node.stop(now + .015);
      this.node = null;
    }
    cancelAnimationFrame(this.frame);
    this.offset = Math.max(0, offset);
    play.textContent = 'Play';
  }

  start() {
    const ctx = this.context;
    this.node = ctx.createBufferSource();
    this.node.buffer = this.buffer;
    this.gain = ctx.createGain();
    this.node.connect(this.gain).connect(ctx.destination);
    const now = ctx.currentTime;
    this.gain.gain.setValueAtTime(0, now);
    this.gain.gain.linearRampToValueAtTime(1, now + .015);
    this.started = now - this.offset;
    this.node.onended = () => this.select(this.buffer, 0, false);
    this.node.start(now, this.offset);
    play.textContent = 'Pause';
    this.display();
  }

  select(buffer, offset = this.position(), resume = !!this.node) {
    this.buffer = buffer;
    seek.max = buffer.duration;
    const ended = offset >= buffer.duration;
    this.stop(ended ? 0 : offset);
    if (resume && !ended) this.start();
    else this.display();
  }
}

const audio = new Player();
play.onclick = async () => {
  audio.context ??= new AudioContext();
  await audio.context.resume();
  if (play.disabled) return;
  if (audio.node) {
    audio.select(audio.buffer, audio.position(), false);
    play.disabled = seek.disabled = !buffers[selected];
  } else if (buffers[selected]) {
    audio.start();
  }
};
seek.oninput = () => audio.select(audio.buffer, Number(seek.value));

const previews = sections.map(section => section.querySelector('audio').src);
const links = sections.map(section => section.querySelector('.downloads a'));
let worker, original, buffers, selected = 0, recording = false;
let busy = false, generation = 0;

function choose(index) {
  selected = index;
  choices[index].checked = true;
  sections.forEach((section, i) => { section.hidden = i !== index; });
  const ready = !!buffers[index];
  play.disabled = seek.disabled = restore.disabled || (!ready && !audio.node);
  if (ready) audio.select(buffers[index]);
  document.getElementById('take').textContent = ready
    ? (recording ? 'Your recording' : 'Sample recording')
    : 'Preparing voice…';
}

function linkedVoice() {
  return Math.max(0, sections.findIndex(section => '#' + section.id === location.hash));
}

// Keep a single job in flight. If the listener selects an unrendered voice,
// render it next. Ignore the last job from a take the listener discarded.
function prepare() {
  if (busy) return;
  const index = buffers[selected] ? buffers.indexOf(null) : selected;
  if (index < 0) return;
  busy = true;
  const take = generation;
  worker.onmessage = ({ data }) => {
    busy = false;
    if (data.error) return fallback();
    if (take === generation) {
      save(index, data);
      if (selected === index) choose(index);
    }
    prepare();
  };
  worker.postMessage({ index: index - 1 });
}

function save(index, channels) {
  const buffer = new AudioBuffer({ length: channels[0].length,
    numberOfChannels: channels.length, sampleRate });
  channels.forEach((samples, ch) => {
    const channel = buffer.getChannelData(ch);
    for (let i = 0; i < samples.length; ++i) channel[i] = samples[i] / 32768;
  });
  buffers[index] = buffer;
  if (recording) {
    links[index].href = URL.createObjectURL(wav(channels));
    links[index].download = sections[index].id + '.wav';
    links[index].hidden = false;
  }
}

function resetLinks() {
  links.forEach((link, i) => {
    if (link.protocol === 'blob:') URL.revokeObjectURL(link.href);
    link.href = previews[i];
    link.removeAttribute('download');
    link.hidden = false;
  });
}

function install(samples) {
  audio.stop(0);
  generation++;
  resetLinks();
  recording = samples !== original;
  restore.hidden = !recording;
  if (recording) links.forEach(link => { link.hidden = true; });
  buffers = choices.map(() => null);
  save(0, [samples]);
  audio.select(buffers[0], 0, false);
  choose(selected);
  worker.postMessage({ samples });
  prepare();
}

let stream, recorder, timer, capture = 0;

// A permission prompt or a decoder can outlive the page that requested it.
function cancelCapture() {
  capture++;
  if (recorder) recorder.onstop = null;
  release();
}

function release() {
  clearInterval(timer);
  stream?.getTracks().forEach(track => track.stop());
  stream = recorder = null;
}

function ready(message) {
  release();
  record.textContent = 'Record';
  record.disabled = restore.disabled = false;
  play.disabled = seek.disabled = !buffers[selected];
  status.textContent = message;
}

async function readTake(parts, take) {
  release();
  try {
    const decoder = new OfflineAudioContext(1, 1, sampleRate);
    const sound = await decoder.decodeAudioData(await new Blob(parts).arrayBuffer());
    if (capture !== take) return;
    const mono = sound.getChannelData(0).subarray(0, sampleRate * 20);
    let peak = 0;
    for (const sample of mono) peak = Math.max(peak, Math.abs(sample));
    if (peak < .0001) return ready('The recording was silent. Try another microphone.');
    const gain = Math.min(32767 / peak, 32768);
    install(Int16Array.from(mono, value => Math.round(value * gain)));
    ready('Press Play to compare. Your recording stays in this tab.');
  } catch {
    if (capture === take) ready('Could not read the recording. Try again.');
  }
}

record.onclick = async () => {
  record.disabled = true;
  if (recorder) {
    clearInterval(timer);
    recorder.stop();
    return;
  }
  audio.stop(0);
  audio.display();
  play.disabled = seek.disabled = restore.disabled = true;
  const take = ++capture;
  status.textContent = 'Waiting for microphone access…';
  try {
    const mic = await navigator.mediaDevices.getUserMedia({ audio: { channelCount: 1 } });
    if (take !== capture) {
      mic.getTracks().forEach(track => track.stop());
      return;
    }
    stream = mic;
    const parts = [];
    recorder = new MediaRecorder(stream);
    recorder.ondataavailable = event => parts.push(event.data);
    recorder.onstop = () => readTake(parts, take);
    recorder.start();
    record.textContent = 'Stop recording';
    record.disabled = false;
    const started = performance.now();
    status.textContent = 'Recording… 0:00 / 0:20';
    timer = setInterval(() => {
      const seconds = (performance.now() - started) / 1000;
      if (seconds >= 20) record.click();
      else {
        const message = 'Recording… ' + clock(seconds) + ' / 0:20';
        if (status.textContent !== message) status.textContent = message;
      }
    }, 100);
  } catch (error) {
    if (take !== capture) return;
    ready(error.name === 'NotAllowedError'
      ? 'Allow microphone access to record. You can still play the sample.'
      : 'Could not start the microphone. You can still play the sample.');
  }
};
restore.onclick = () => { install(original); status.textContent = hint; };

function fallback() {
  worker?.terminate();
  cancelCapture();
  audio.stop(0);
  resetLinks();
  player.hidden = true;
  sections.forEach(section => {
    section.hidden = false;
    section.querySelector('audio').hidden = false;
  });
}

async function bytes(url) {
  const response = await fetch(url);
  if (!response.ok) throw new Error(url);
  return response.arrayBuffer();
}

async function setup() {
  if (!window.WebAssembly || !window.AudioContext || !window.Worker) return;
  const [module, sample] = await Promise.all([bytes(player.dataset.wasm), bytes(previews[0])]);
  // The catalogue always ships a mono 44.1 kHz PCM16 source.
  const decoder = new OfflineAudioContext(1, 1, sampleRate);
  const source = await decoder.decodeAudioData(sample);
  original = Int16Array.from(source.getChannelData(0), s => Math.round(s * 32768));
  worker = new Worker('render.js', { type: 'module' });
  worker.onerror = fallback;
  worker.postMessage({ module }, [module]);
  sections.forEach(section => {
    const example = section.querySelector('audio');
    example.pause();
    example.hidden = true;
  });
  selected = linkedVoice();
  choices.forEach((choice, i) => {
    choice.onchange = () => {
      choose(i);
      history.replaceState(null, '', '#' + choice.value);
    };
  });
  window.addEventListener('hashchange', () => { if (!player.hidden) choose(linkedVoice()); });
  window.addEventListener('pagehide', () => {
    audio.stop(0);
    cancelCapture();
    ready(hint);
    audio.display();
  });
  record.hidden = status.hidden = !navigator.mediaDevices?.getUserMedia || !window.MediaRecorder;
  install(original);
  player.hidden = false;
}
setup().catch(fallback);
