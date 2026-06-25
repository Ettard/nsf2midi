#include "../nsf_cpu/nsf_bus.h"
#include <cstdio>
#include <cstring>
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

    // Dump 引擎关键区域
    printf("=== Note setup routine ($8200-$8280) ===\n");
    for (int a=0x8200; a<=0x8280; a++) printf("%02X ", bus.read(a));
    printf("\n\nDisassembly attempt:\n");
    // Simple linear sweep disassembler
    for (int a=0x8200; a<=0x8280; ) {
        uint8_t op=bus.read(a);
        printf("$%04X: %02X ", a, op);
        const char* inst="???";
        int len=1;
        switch(op) {
            case 0xA9: inst="LDA #"; len=2; break;
            case 0xA5: inst="LDA zp"; len=2; break;
            case 0xB5: inst="LDA zp,X"; len=2; break;
            case 0xAD: inst="LDA abs"; len=3; break;
            case 0xBD: inst="LDA abs,X"; len=3; break;
            case 0xB9: inst="LDA abs,Y"; len=3; break;
            case 0xA1: inst="LDA (zp,X)"; len=2; break;
            case 0xB1: inst="LDA (zp),Y"; len=2; break;
            case 0x85: inst="STA zp"; len=2; break;
            case 0x95: inst="STA zp,X"; len=2; break;
            case 0x8D: inst="STA abs"; len=3; break;
            case 0x9D: inst="STA abs,X"; len=3; break;
            case 0xA0: inst="LDY #"; len=2; break;
            case 0xA2: inst="LDX #"; len=2; break;
            case 0xA4: inst="LDY zp"; len=2; break;
            case 0xA8: inst="TAY"; break;
            case 0xAA: inst="TAX"; break;
            case 0xE8: inst="INX"; break;
            case 0xC8: inst="INY"; break;
            case 0xCA: inst="DEX"; break;
            case 0x88: inst="DEY"; break;
            case 0x60: inst="RTS"; break;
            case 0x4C: inst="JMP abs"; len=3; break;
            case 0x20: inst="JSR abs"; len=3; break;
            case 0x6C: inst="JMP (abs)"; len=3; break;
            case 0xC9: inst="CMP #"; len=2; break;
            case 0xC0: inst="CPY #"; len=2; break;
            case 0xE0: inst="CPX #"; len=2; break;
            case 0xD0: inst="BNE"; len=2; break;
            case 0xF0: inst="BEQ"; len=2; break;
            case 0xB0: inst="BCS"; len=2; break;
            case 0x90: inst="BCC"; len=2; break;
            case 0x10: inst="BPL"; len=2; break;
            case 0x30: inst="BMI"; len=2; break;
            case 0x50: inst="BVC"; len=2; break;
            case 0x70: inst="BVS"; len=2; break;
            case 0x0A: inst="ASL A"; break;
            case 0x4A: inst="LSR A"; break;
            case 0x2A: inst="ROL A"; break;
            case 0x6A: inst="ROR A"; break;
            case 0x18: inst="CLC"; break;
            case 0x38: inst="SEC"; break;
            case 0xE6: inst="INC zp"; len=2; break;
            case 0xC6: inst="DEC zp"; len=2; break;
            case 0x65: inst="ADC zp"; len=2; break;
            case 0x69: inst="ADC #"; len=2; break;
            case 0x29: inst="AND #"; len=2; break;
            case 0x09: inst="ORA #"; len=2; break;
            case 0x48: inst="PHA"; break;
            case 0x68: inst="PLA"; break;
            case 0x08: inst="PHP"; break;
            case 0x28: inst="PLP"; break;
            case 0x00: inst="BRK"; break;
        }
        printf("%s", inst);
        if (len>=2) printf(" $%02X", bus.read(a+1));
        if (len>=3) printf(" $%02X", bus.read(a+2));
        printf("\n");
        a+=len;
    }

    // 显示 Volume envelope routine ($82C0-$82F0)
    printf("\n=== Volume routine ($82C0-$82F0) ===\n");
    for (int a=0x82C0; a<=0x82F0; a++) printf("%02X ", bus.read(a));
    printf("\n\nDisassembly:\n");
    for (int a=0x82C0; a<=0x82F0; ) {
        uint8_t op=bus.read(a);
        printf("$%04X: %02X ", a, op);
        // Same disassembler...
        const char* inst="???";
        int len=1;
        switch(op) {
            case 0xA9: inst="LDA #"; len=2; break;
            case 0xA5: inst="LDA zp"; len=2; break;
            case 0xB5: inst="LDA zp,X"; len=2; break;
            case 0xAD: inst="LDA abs"; len=3; break;
            case 0xBD: inst="LDA abs,X"; len=3; break;
            case 0xB9: inst="LDA abs,Y"; len=3; break;
            case 0xB1: inst="LDA (zp),Y"; len=2; break;
            case 0x85: inst="STA zp"; len=2; break;
            case 0x95: inst="STA zp,X"; len=2; break;
            case 0x8D: inst="STA abs"; len=3; break;
            case 0x9D: inst="STA abs,X"; len=3; break;
            case 0xA0: inst="LDY #"; len=2; break;
            case 0xA2: inst="LDX #"; len=2; break;
            case 0xA4: inst="LDY zp"; len=2; break;
            case 0xA8: inst="TAY"; break;
            case 0xAA: inst="TAX"; break;
            case 0xE8: inst="INX"; break;
            case 0xC8: inst="INY"; break;
            case 0xCA: inst="DEX"; break;
            case 0x88: inst="DEY"; break;
            case 0x60: inst="RTS"; break;
            case 0x4C: inst="JMP abs"; len=3; break;
            case 0x20: inst="JSR abs"; len=3; break;
            case 0xC9: inst="CMP #"; len=2; break;
            case 0xE0: inst="CPX #"; len=2; break;
            case 0xD0: inst="BNE"; len=2; break;
            case 0xF0: inst="BEQ"; len=2; break;
            case 0xB0: inst="BCS"; len=2; break;
            case 0x90: inst="BCC"; len=2; break;
            case 0x10: inst="BPL"; len=2; break;
            case 0x30: inst="BMI"; len=2; break;
            case 0x0A: inst="ASL A"; break;
            case 0x4A: inst="LSR A"; break;
            case 0x18: inst="CLC"; break;
            case 0x38: inst="SEC"; break;
            case 0xE6: inst="INC zp"; len=2; break;
            case 0xC6: inst="DEC zp"; len=2; break;
            case 0x65: inst="ADC zp"; len=2; break;
            case 0x69: inst="ADC #"; len=2; break;
            case 0x29: inst="AND #"; len=2; break;
            case 0x09: inst="ORA #"; len=2; break;
            case 0x48: inst="PHA"; break;
            case 0x68: inst="PLA"; break;
            case 0x84: inst="STY zp"; len=2; break;
            case 0x86: inst="STX zp"; len=2; break;
            case 0x24: inst="BIT zp"; len=2; break;
        }
        printf("%s", inst);
        if (len>=2) printf(" $%02X", bus.read(a+1));
        if (len>=3) printf(" $%02X", bus.read(a+2));
        printf("\n");
        a+=len;
    }

    return 0;
}
