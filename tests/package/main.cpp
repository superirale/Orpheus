#include <orpheus/Orpheus.h>

#include <iostream>

int main() {
  Orpheus::AudioManager audio; // no Init(): CI machines have no audio device
  audio.CreateBus("Voice");
  audio.Update(0.01f);
  const auto played = audio.PlayEvent("unknown");
  if (played || played.GetError().Code() != Orpheus::ErrorCode::EventNotFound) {
    std::cerr << "unexpected result from PlayEvent\n";
    return 1;
  }
  std::cout << "Orpheus package works\n";
  return 0;
}
