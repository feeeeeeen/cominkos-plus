/**
 * @file audio_test.h
 * @brief Audio test build (-DCIP_AUDIOTEST=1; docs/development-ja.md):
 *        whether the speaker path works on this unit. S31 I2S (slave) ->
 *        BH1098 (AT mode 1, local audio) -> NS4150 amplifier -> speaker.
 *
 * At start-up, before the app's first screen: a text screen, the BH1098 set
 * to AT mode 1 (every command and reply logged with its time; the vendor's
 * retries, then a power reset of the chip, and the tones played whatever
 * came back), I2S opened, its clock counted, then 1 kHz at about -24, -12
 * and -6 dBFS (1 s each), a sweep 300 Hz -> 4 kHz and a two-note chime.
 * Then the operation sound audition (docs/development-ja.md,
 * key_sound.h, key_sound_player.h): each of the 7 buttons (BOOT, VOL+,
 * VOL-, POWER, touch HOME / PREV / NEXT) plays its sound at press-down, the
 * long sound at 0.8 s held, the double sound for a press within 0.4 s of
 * the last release. Touch boxes choose the timbre, the level, the
 * amplifier's lead (0..300 ms) and hold (0.3 s .. never) and the DMA
 * shape, run K1 (panel updates with and without sound; K2 and K3 logged
 * with it), the amplifier's current (docs/development-ja.md: the
 * gauge over 5 phases of 3 min, the result on the screen and appended to
 * /.cominkos-plus/audiotest_power.txt on the SD), its start-up probe (a
 * train of numbered blips after the lead, 10.2), play the tone sequence or
 * 1 kHz for 5 s again, and end the test (as does BOOT held 3 s: on to the
 * normal app, amplifier off and I2S closed first). Power held 3 s = power
 * off. Every wait has a timeout.
 *
 * Normal builds have none of this test (nor main/app/audio_out.*).
 */

#pragma once

#ifdef CIP_AUDIOTEST

namespace audio_test {

/**
 * @brief The test, after the board and the settings are up. Returns when
 *        BOOT is pressed (the app then starts as usual).
 */
void Run();

} // namespace audio_test

#endif
