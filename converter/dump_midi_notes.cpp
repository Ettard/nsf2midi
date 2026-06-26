#include <cstdio>
#include <cstdint>
#include <vector>
#include <cstring>
#include <cstdlib>

int read_varlen(FILE* f, uint32_t& val) {
    val = 0; uint8_t b;
    do { if (fread(&b,1,1,f)!=1) return 0; val = (val<<7)|(b&0x7F); } while (b&0x80);
    return 1;
}

uint16_t bswap16(uint16_t x) { return (x>>8)|(x<<8); }
uint32_t bswap32(uint32_t x) { return (x>>24)|((x>>8)&0xFF00)|((x<<8)&0xFF0000)|(x<<24); }

int main(int argc, char** argv) {
    if (argc < 2) return 1;
    FILE* f = fopen(argv[1], "rb");
    char chunk[5]={0}; uint32_t len;
    fread(chunk,1,4,f); fread(&len,4,1,f); len=bswap32(len);
    uint16_t format, ntrks, division;
    fread(&format,2,1,f); format=bswap16(format);
    fread(&ntrks,2,1,f); ntrks=bswap16(ntrks);
    fread(&division,2,1,f); division=bswap16(division);
    printf("Format=%d Tracks=%d PPQ=%d\n", format, ntrks, division);

    struct NoteEvent { uint32_t tick; int ch; int note; int vel; bool is_on; };
    std::vector<NoteEvent> notes[5];

    for (int trk = 0; trk < ntrks; trk++) {
        fread(chunk,1,4,f); fread(&len,4,1,f); len=bswap32(len);
        long start = ftell(f);
        uint32_t tick = 0; uint8_t running = 0;
        while (ftell(f) < start + (long)len) {
            uint32_t delta; read_varlen(f, delta); tick += delta;
            uint8_t b; fread(&b,1,1,f);
            uint8_t cmd;
            if (b < 0x80) { fseek(f,-1,SEEK_CUR); cmd=running; }
            else { cmd=b; running=b; }
            int ch = cmd & 0x0F;
            if ((cmd&0xF0)==0x90 || (cmd&0xF0)==0x80) {
                uint8_t n,v; fread(&n,1,1,f); fread(&v,1,1,f);
                bool on = ((cmd&0xF0)==0x90 && v>0);
                if (ch>=1 && ch<=4) notes[ch].push_back({tick,ch,n,v,on});
            } else if ((cmd&0xF0)==0xC0) { fseek(f,1,SEEK_CUR); }
            else if ((cmd&0xF0)==0xB0) { fseek(f,2,SEEK_CUR); }
            else if ((cmd&0xF0)==0xE0) { fseek(f,2,SEEK_CUR); }
            else { fseek(f,1,SEEK_CUR); } // meta/sysex — skip len byte too
        }
    }
    fclose(f);

    for (int ch = 1; ch <= 4; ch++) {
        if (notes[ch].empty()) continue;
        printf("\n=== Ch%d (%zu events) ===\n", ch, notes[ch].size());
        
        int dur_counts[500]={0};
        const char* nn[]={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
        
        for (size_t i=0;i<notes[ch].size();i++) {
            if (!notes[ch][i].is_on) continue;
            uint32_t end=0;
            for (size_t j=i+1;j<notes[ch].size();j++) {
                if (!notes[ch][j].is_on && notes[ch][j].note==notes[ch][i].note) { end=notes[ch][j].tick; break; }
                if (notes[ch][j].is_on && notes[ch][j].note==notes[ch][i].note) { end=notes[ch][j].tick; break; }
            }
            if (end==0) end=notes[ch][i].tick+20;
            int dur = (int)(end - notes[ch][i].tick);
            if (dur<500) dur_counts[dur]++;
        }
        
        printf("Ticks: ");
        for (int d=1;d<100;d++) if (dur_counts[d]>0) printf("%d(%d) ",d,dur_counts[d]);
        printf("\nFrames (~20tk/fr): ");
        for (int d=1;d<100;d++) if (dur_counts[d]>0) printf("%.0f(%d) ",(double)d/20.0,dur_counts[d]);
        printf("\n");
    }
    return 0;
}
