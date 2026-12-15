#include <Audio.h>
#include <VoiceChangerCommon.h>

#include "SelectedVoice.h"
#include "VoiceStream.h"

constexpr unsigned int switchPin = 2;
constexpr auto offMode = voicechanger::OffMode::Bypass;
constexpr voicechanger::AudioShieldMicrophoneConfig microphone = {30U, 0.5f};

AudioInputI2S audioInput;
voicechanger::VoiceStream<decltype(engine)> effect(engine, offMode);
AudioOutputI2S audioOutput;
AudioOutputUSB usbOutput;
AudioControlSGTL5000 shield;
AudioConnection inputCord(audioInput, 0, effect, 0);
AudioConnection leftCord(effect, 0, audioOutput, 0);
constexpr unsigned int rightChannel = voicechanger::isStereo<decltype(engine)> ? 1 : 0;
AudioConnection rightCord(effect, rightChannel, audioOutput, 1);
AudioConnection usbLeftCord(effect, 0, usbOutput, 0);
AudioConnection usbRightCord(effect, rightChannel, usbOutput, 1);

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
