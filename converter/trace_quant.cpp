#include <cstdio>
#include <cstdint>
int read_vl(FILE* f, uint32_t& v) { v=0; uint8_t b; do { if(fread(&b,1,1,f)!=1) return 0; v=(v<<7)|(b&0x7F); } while(b&0x80); return 1; }
uint16_t sw16(uint16_t x) { return (x>>8)|(x<<8); }
uint32_t sw32(uint32_t x) { return (x>>24)|((x>>8)&0xFF00)|((x<<8)&0xFF0000)|(x<<24); }
int main(int argc, char** argv) {
    FILE* f = fopen(argv[1], "rb");
    char c[5]={0}; uint32_t len; uint16_t fmt,ntrks,div;
    fread(c,1,4,f); fread(&len,4,1,f); len=sw32(len);
    fread(&fmt,2,1,f); fmt=sw16(fmt); fread(&ntrks,2,1,f); ntrks=sw16(ntrks); fread(&div,2,1,f); div=sw16(div);

    for(int t=0;t<ntrks;t++) {
        fread(c,1,4,f); fread(&len,4,1,f); len=sw32(len);
        long start=ftell(f); uint32_t tick=0; uint8_t running=0;
        struct Ev { uint32_t tick; int ch,note,vel; bool on; };
        Ev prev[4][128]={}; // per channel, per note
        while(ftell(f)<start+(long)len) {
            uint32_t dt; read_vl(f,dt); tick+=dt;
            uint8_t b; fread(&b,1,1,f); uint8_t cmd;
            if(b<0x80){fseek(f,-1,SEEK_CUR);cmd=running;}else{cmd=b;running=b;}
            int ch=cmd&0x0F;
            if((cmd&0xF0)==0x90||(cmd&0xF0)==0x80){
                uint8_t n,v; fread(&n,1,1,f); fread(&v,1,1,f);
                bool on=((cmd&0xF0)==0x90 && v>0);
                if(on){
                    if(prev[ch][n].on){ // OVERLAP! same note still on
                        printf("OVERLAP: ch%d note %d tick %u → new note_on before note_off (prev on at tick %u)\n",
                               ch, n, tick, prev[ch][n].tick);
                    }
                    prev[ch][n]={tick,ch,n,v,true};
                } else {
                    prev[ch][n].on=false;
                }
            } else if((cmd&0xF0)==0xC0) fseek(f,1,SEEK_CUR);
            else if((cmd&0xF0)==0xB0) fseek(f,2,SEEK_CUR);
            else if((cmd&0xF0)==0xE0) fseek(f,2,SEEK_CUR);
            else fseek(f,1,SEEK_CUR);
        }
    }
    fclose(f);
    // Show first 60 note events
    printf("\nFirst 60 note events:\n");
    f=fopen(argv[1],"rb");
    fread(c,1,4,f); fread(&len,4,1,f);
    fread(&fmt,2,1,f); fread(&ntrks,2,1,f); fread(&div,2,1,f);
    for(int t=0;t<ntrks;t++){
        fread(c,1,4,f); fread(&len,4,1,f); len=sw32(len);
        long start=ftell(f); uint32_t tick=0; uint8_t running=0; int cnt=0;
        while(ftell(f)<start+(long)len && cnt<60){
            uint32_t dt; read_vl(f,dt); tick+=dt;
            uint8_t b; fread(&b,1,1,f); uint8_t cmd;
            if(b<0x80){fseek(f,-1,SEEK_CUR);cmd=running;}else{cmd=b;running=b;}
            int ch=cmd&0x0F;
            if((cmd&0xF0)==0x90||(cmd&0xF0)==0x80){
                uint8_t n,v; fread(&n,1,1,f); fread(&v,1,1,f);
                bool on=((cmd&0xF0)==0x90 && v>0);
                const char* nn[]={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
                printf("tick=%5u ch%d %s %s%d v=%d\n", tick, ch, on?"ON":"OFF", nn[n%12], n/12-1, v);
                cnt++;
            } else if((cmd&0xF0)==0xC0) fseek(f,1,SEEK_CUR);
            else if((cmd&0xF0)==0xB0) fseek(f,2,SEEK_CUR);
            else if((cmd&0xF0)==0xE0) fseek(f,2,SEEK_CUR);
            else fseek(f,1,SEEK_CUR);
        }
    }
    fclose(f);
    return 0;
}
