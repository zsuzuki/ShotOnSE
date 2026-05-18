#include "ShotOnSE/ShotOnSE.hpp"

#include <chrono>
#include <iostream>
#include <thread>

int main()
{
    try {
        auto attack = shotonse::SoundBuffer::loadWav("resources/se/attack01.wav");
        auto hit = shotonse::SoundBuffer::loadWav("resources/se/hit01.wav");

        shotonse::SoundPlayer player;

        std::cout << "attack01.wav: " << attack.durationSeconds() << " sec\n";
        std::cout << "hit01.wav: " << hit.durationSeconds() << " sec\n";

        player.play(attack);
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        player.play(hit);
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        player.play(attack, 0.6f);

        std::this_thread::sleep_for(std::chrono::seconds(2));
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }

    return 0;
}
