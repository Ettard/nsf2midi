# Converter Test Cases

Test NSF file: `../examples/Fire Emblem Gaiden.nsf` (35 tracks, NTSC 60Hz)

## 1. Single Song Conversion

### 1a. NSF → MIDI (single song, auto-stop)
```bash
./nsf2midi -n 0 -s 300 ../examples/Fire_Emblem_Gaiden.nsf -o test.mid
```
Expected: ~181 notes, stops at frame ~1169 (auto-detect silence), DMC=0 skipped.
(Note: -s 300 automatically raises max_frames to 99999 as safety ceiling.)

### 1b. NSF → NBS (single song, auto-stop)
```bash
./nsf2nbs -n 0 -s 300 ../examples/Fire_Emblem_Gaiden.nsf -o test.nbs
```
Expected: 181 notes at 60 ticks/sec. Can open in Open Note Block Studio.

### 1c. MIDI → NBS (round-trip)
```bash
./nsf2midi -n 0 -s 300 ../examples/Fire_Emblem_Gaiden.nsf -o test.mid
./midi2nbs test.mid -o test_rt.nbs
```
Expected: ~180 notes (1 note may be lost at boundary), 66 out-of-range clamped.

## 2. Batch Conversion

### 2a. NSF → MIDI (all 35 songs)
```bash
./nsf2midi -a -s 300 ../examples/Fire_Emblem_Gaiden.nsf
```
Expected: 35 `.mid` files named `Fire_Emblem_Gaiden_01.mid` ... `_35.mid`.
Each auto-stops on silence; safety ceiling = 99999 frames (auto-raised when -s is set).

### 2b. NSF → NBS (all 35 songs)
```bash
./nsf2nbs -a -s 300 ../examples/Fire_Emblem_Gaiden.nsf
```
Expected: 35 `.nbs` files, 60 ticks/sec each.

## 3. Edge Cases

### 3a. Invalid NSF file
```bash
./nsf2midi /dev/null
```
Expected: "Not a valid NSF file" error.

### 3b. Song number out of range
```bash
./nsf2midi -n 99 ../examples/Fire_Emblem_Gaiden.nsf
```
Expected: "No songs to convert" or clamps to last song.

### 3c. No output specified
```bash
./nsf2midi -n 0 ../examples/Fire_Emblem_Gaiden.nsf
```
Expected: Auto-generates filename from song name (e.g., `Fire_Emblem_Gaiden.mid`).

## 4. Pitch Range Verification

```
NES Pulse:   timer 0-2047 → 55Hz(MIDI 33) to 111861Hz(MIDI 165)
             NBS key 0 (perfect low-end alignment)
             Loses keys 88-132 (above MIDI 120, rarely used)

NES Triangle: timer 0-2047 → 27Hz(MIDI 21) to 55930Hz(MIDI 153)
              Loses 12 low semitones (MIDI 21-32, i.e., A0-A2)
              Clamped to NBS key 0

NBS range:   MIDI 33 (A2, 110 Hz) to MIDI 120 (C9, 8372 Hz)
```

## 5. Channel Mapping Verification

| NSF Channel | MIDI Ch | MIDI Program | NBS Layer | NBS Instrument |
|-------------|---------|-------------|-----------|----------------|
| Pulse 1 | 1 | 80 (Square) | 0 | 12 (Bit) |
| Pulse 2 | 2 | 80 (Square) | 1 | 12 (Bit) |
| Triangle | 3 | 89 (Pad) | 2 | 6 (Flute) |
| Noise | 10 (perc) | GM drum map | 3 | 2/3/4 (by period) |
| DMC | skipped | — | — | — |
