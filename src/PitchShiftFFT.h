#ifndef pitch_shift_fft_h_
#define pitch_shift_fft_h_

#include <Arduino.h>
#include <AudioStream.h>
#include <arm_math.h>

namespace voicechanger {

/**
 * Raise or lower a voice while keeping the timing of the words. The ratio
 * multiplies each frequency. A ratio of 2 raises the voice one octave, 0.5
 * lowers it one octave and 1 keeps the original pitch.
 *
 * Each call to processBlock() replaces 128 mono samples. The processor
 * measures frequencies in overlapping groups of 1024 samples and blends
 * the shifted groups back together. This adds 896 samples of delay (about
 * 20 ms at 44.1 kHz). Keep one processor per stream.
 */
class PitchShiftProcessor
{
public:
  PitchShiftProcessor();
  explicit PitchShiftProcessor(float ratio);
  void processBlock(int16_t *samples);
  // >1.0 shifts up and <1.0 shifts down. Non-finite and non-positive
  // values are ignored, preserving the last valid ratio.
  void setPitchRatio(float ratio);
  // Clear all streaming audio and phase history while preserving pitchRatio.
  // Pause Audio updates before calling this on target hardware.
  void reset();

  static const int FFT_SIZE = 1024;
  static const int NUM_BINS = FFT_SIZE / 2 + 1; // bin 0 (DC) .. bin FFT_SIZE/2 (Nyquist)
  static const int HOP_SIZE = 256;              // must be a multiple of AUDIO_BLOCK_SAMPLES
  static const int OUT_FIFO_SIZE = 1024;        // power of 2, >= 2x HOP_SIZE
  static constexpr unsigned latencySamples = FFT_SIZE - AUDIO_BLOCK_SAMPLES;

private:
  void processFrame();

  float pitchRatio;
  float window[FFT_SIZE]; // Hann, used for both analysis and synthesis

  float inBuf[FFT_SIZE]; // sliding history of the most recent input samples
  int inBufFill;         // new input samples accumulated since the last hop

  arm_rfft_fast_instance_f32 rfft;
  // CMSIS fast RFFT requires distinct N-float input and output buffers. Its
  // frequency output packs DC and Nyquist into the first two elements.
  float fftTimeBuf[FFT_SIZE];
  float fftFreqBuf[FFT_SIZE];

  float lastPhase[NUM_BINS];       // analysis phase from the previous hop
  float synthPhaseAccum[NUM_BINS]; // running output phase, per output bin
  float synthMag[NUM_BINS];        // scratch: magnitude assigned per output bin this hop
  float synthFreq[NUM_BINS];       // scratch: shifted true frequency (in bins) per output bin

  float outAccum[FFT_SIZE]; // overlap-add accumulator, aligned to the newest frame

  int16_t outFifo[OUT_FIFO_SIZE];
  unsigned int outFifoHead, outFifoTail, outFifoCount;
};

} // namespace voicechanger

#endif
