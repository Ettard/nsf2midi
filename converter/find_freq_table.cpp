// Search for NES frequency table in ROM
#include "../nsf_cpu/nsf_bus.h"
#include <cstdio>
#include <cmath>
#include <vector>
using namespace std;

struct NsfHeader { uint8_t magic[5],version,total_songs,starting_song; uint16_t load_addr,init_addr,play_addr; char song_name[32],artist[32],copyright[32]; uint16_t ntsc_speed; uint8_t bankswitch[8]; uint16_t pal_speed; uint8_t pal_ntsc_bits,extra_chip,reserved[4]; };
static const uint8_t NSF_MAGIC[5]={'N','E','S','M',0x1A};

int main() {
    FILE* f = fopen("../examples/Fire_Emblem_Gaiden.nsf","rb");
    NsfHeader hdr; fread(&hdr,sizeof(hdr),1,f);
    fseek(f,0,SEEK_END); size_t sz=ftell(f)-sizeof(hdr);
    vector<uint8_t> rom(sz);
    fseek(f,sizeof(hdr),SEEK_SET); fread(rom.data(),1,sz,f); fclose(f);
    NsfBus bus; bus.load_nsf(rom.data(),sz,hdr.load_addr); bus.set_bankswitch_init(hdr.bankswitch);

    // 已知: note $18 → timer=452 ($01C4)
    // 在 ROM 中搜索 $C4 $01 (little-endian timer=452)
    printf("=== 搜索 timer=452 ($01C4) ===\n");
    for (int bank=0; bank<8; bank++) {
        for (int off=0; off<0x1000-16; off+=2) {
            uint16_t addr = 0x8000 + bank*0x1000 + off;
            uint8_t lo=bus.read(addr), hi=bus.read(addr+1);
            if (lo==0xC4 && hi==0x01) {
                printf("  Found at $%04X (bank %d, offset $%03X)\n", addr, bank, off);
            }
        }
    }

    // 搜索 16-bit 递减序列 (频率表的特征)
    printf("\n=== 搜索 16-bit 递减序列 (可能是频率表) ===\n");
    for (int bank=0; bank<8; bank++) {
        for (int off=0; off<0x1000-32; off+=2) {
            int dec=0;
            for (int i=0; i<8; i++) {
                uint16_t v1=bus.read(0x8000+bank*0x1000+off+i*2)|(bus.read(0x8000+bank*0x1000+off+i*2+1)<<8);
                uint16_t v2=bus.read(0x8000+bank*0x1000+off+i*2+2)|(bus.read(0x8000+bank*0x1000+off+i*2+3)<<8);
                if (v2<v1 && v1<0x800 && v2>=8) dec++;
            }
            if (dec>=7) { // 连续递减 7 次以上
                printf("  Bank %d, $%04X: ", bank, off);
                for (int i=0; i<12; i++) {
                    uint16_t v=bus.read(0x8000+bank*0x1000+off+i*2)|(bus.read(0x8000+bank*0x1000+off+i*2+1)<<8);
                    printf("%04X ", v);
                }
                printf("\n");
            }
        }
    }

    // 验证 note code 0 的 timer
    printf("\n=== 查找可能的频率表起始 ===\n");
    // 假设表在 bank 1 ($9000-$9FFF), 这是数据区
    printf("$9000-$9100 raw (as 16-bit LE pairs):\n");
    for (int i=0; i<64; i++) {
        uint16_t v=bus.read(0x9000+i*2)|(bus.read(0x9000+i*2+1)<<8);
        if (v>0 && v<0x800) {
            double freq=1789773.0/(16.0*(v+1));
            int midi=(int)(12.0*log(freq/440.0)/log(2.0)+69.0+0.5);
            printf("  [%2d] timer=%4d (%04X)  freq=%7.1f Hz  MIDI=%3d\n", i, v, v, freq, midi);
        }
    }

    return 0;
}
