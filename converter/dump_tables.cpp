#include "../nsf_cpu/nsf_bus.h"
#include <cstdio>
#include <cmath>
#include <vector>
using namespace std;

int main() {
    FILE* f = fopen("../examples/Fire_Emblem_Gaiden.nsf","rb");
    struct NsfHeader { uint8_t magic[5],version,total_songs,starting_song; uint16_t load_addr,init_addr,play_addr; char song_name[32],artist[32],copyright[32]; uint16_t ntsc_speed; uint8_t bankswitch[8]; uint16_t pal_speed; uint8_t pal_ntsc_bits,extra_chip,reserved[4]; } hdr;
    fread(&hdr,sizeof(hdr),1,f);
    fseek(f,0,SEEK_END); size_t sz=ftell(f)-sizeof(hdr);
    vector<uint8_t> rom(sz);
    fseek(f,sizeof(hdr),SEEK_SET); fread(rom.data(),1,sz,f); fclose(f);
    NsfBus bus; bus.load_nsf(rom.data(),sz,hdr.load_addr); bus.set_bankswitch_init(hdr.bankswitch);

    // 频率表在 $86F8 (来自反汇编: LDA $86F8,Y)
    printf("=== Frequency Table at $86F8 (128 entries) ===\n");
    printf("Index  Timer  Freq(Hz)  MIDI  Note\n");
    for (int i=0; i<96; i++) {
        uint8_t lo=bus.read(0x86F8+i*2);
        uint8_t hi=bus.read(0x86F8+i*2+1);
        uint16_t timer = lo | ((hi & 7) << 8);
        // The high byte might include length counter bits (bit7-3)
        // Extract only timer bits
        uint16_t tval = lo | ((hi & 7) << 8);
        if (tval >= 8 && tval <= 0x7FF) {
            double freq = 1789773.0 / (16.0 * (tval + 1));
            int midi = (int)(12.0 * log(freq/440.0)/log(2.0) + 69.0 + 0.5);
            if (midi >= 0 && midi <= 127) {
                const char* notes[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
                printf("  [%3d] %04X  %7.1f  %3d  %s%d",
                       i, tval, freq, midi, notes[midi%12], midi/12-1);
                // Mark our reference note
                if (i == 0x18) printf("  ← note $18 (observed B3=47)");
                printf("\n");
            }
        }
    }

    // 显示表的前 32 字节的 raw hex
    printf("\n$86F8-$8718 raw:\n  ");
    for (int i=0; i<64; i++) printf("%02X ", bus.read(0x86F8+i));
    printf("\n");

    // 查找 $86F8 表在 ROM 文件中的实际偏移
    printf("\n=== 寻找乐器/包络表 ===\n");
    // 乐器初始化时用的值: duty/vol 和 sweep
    // 查看 $8130-$81FF (可能包含乐器表)
    printf("$8130-$81FF (possible instrument area):\n");
    for (int row=0; row<13; row++) {
        printf("  $%04X:", 0x8130+row*16);
        for (int col=0; col<16; col++) printf(" %02X", bus.read(0x8130+row*16+col));
        printf("\n");
    }

    // 也查看 $8600-$86F7 (频率表前面的区域)
    printf("\n$86E0-$86F7 (before freq table):\n  ");
    for (int i=0; i<24; i++) printf("%02X ", bus.read(0x86E0+i));
    printf("\n");

    return 0;
}
