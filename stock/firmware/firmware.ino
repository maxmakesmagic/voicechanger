#include <Audio.h>
#include <VoiceChangerCommon.h>

#include "SelectedVoice.h"
#include "StockVoice.h"

constexpr unsigned int switchPin = 2;
constexpr auto offMode = voicechanger::OffMode::Bypass;
constexpr voicechanger::AudioShieldMicrophoneConfig microphone = {40U, 0.5f};

AudioInputI2S audioInput;
voicechanger::StockVoice<decltype(engine)> effect(engine, offMode);
AudioOutputI2S audioOutput;
AudioControlSGTL5000 shield;
AudioConnection inputCord(audioInput, 0, effect, 0);
AudioConnection leftCord(effect, 0, audioOutput, 0);
AudioConnection rightCord(effect, 0, audioOutput, 1);

voicechanger::AudioUsageReporter usage;
voicechanger::VoiceSwitch voiceSwitch(true);

void setup()
{
  Serial.begin(9600);
  pinMode(switchPin, INPUT_PULLUP);
  const bool enabled = digitalRead(switchPin) == HIGH;
  voiceSwitch = voicechanger::VoiceSwitch(enabled);
  effect.control.setEnabled(enabled);
  AudioMemory(20);
  voicechanger::configureAudioShieldMicrophone(shield, microphone);
}

void loop()
{
  effect.control.setEnabled(voiceSwitch.update(digitalRead(switchPin) == HIGH, millis()));
  usage.reportIfDue(effect, voiceName);
}
