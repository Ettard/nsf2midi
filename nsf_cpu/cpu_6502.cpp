#include "cpu_6502.h"
#include <cassert>
#include <cstring>
#include <cstdio>

Cpu6502::Cpu6502() {
    a = x = y = 0;
    sp = 0xFD;
    pc = 0;
    p.reg = 0x34; // I=1, unused=1
    cycle_count = 0;
    remain_cycles = 0;
    nmi_pending = irq_pending = false;
    helper_addr = 0;
    implied_flag = false;
}

// ============================================================
// Bus I/O
// ============================================================

uint8_t Cpu6502::bus_read(uint16_t addr) {
    if (bus_read_fn) return bus_read_fn(addr);
    return 0;
}

void Cpu6502::bus_write(uint16_t addr, uint8_t data) {
    if (bus_write_fn) bus_write_fn(addr, data);
}

uint8_t Cpu6502::fetch_operand() {
    if (implied_flag) return a;
    return bus_read(helper_addr);
}

void Cpu6502::store_operand(uint8_t val) {
    if (implied_flag) { a = val; return; }
    bus_write(helper_addr, val);
}

void Cpu6502::stack_push(uint8_t val) {
    bus_write(0x0100 + sp, val);
    --sp;
}

uint8_t Cpu6502::stack_pop() {
    ++sp;
    return bus_read(0x0100 + sp);
}

void Cpu6502::set_flag(int flag, bool v) {
    if (v) p.reg |= (1 << flag);
    else   p.reg &= ~(1 << flag);
}

bool Cpu6502::get_flag(int flag) {
    return (p.reg >> flag) & 1;
}

// ============================================================
// Addressing Modes
// ============================================================

void Cpu6502::addr_IMP() { implied_flag = true; }

void Cpu6502::addr_IMM() { helper_addr = pc++; }

void Cpu6502::addr_ZP0() { helper_addr = bus_read(pc++); }

void Cpu6502::addr_ZPX() { helper_addr = (bus_read(pc++) + x) & 0x00FF; }

void Cpu6502::addr_ZPY() { helper_addr = (bus_read(pc++) + y) & 0x00FF; }

void Cpu6502::addr_REL() {
    helper_addr = bus_read(pc++);
    if (helper_addr & 0x80) helper_addr |= 0xFF00;
}

void Cpu6502::addr_ABS() {
    uint16_t lo = bus_read(pc++);
    uint16_t hi = bus_read(pc++);
    helper_addr = (hi << 8) | lo;
}

void Cpu6502::addr_ABX() {
    uint16_t lo = bus_read(pc++);
    uint16_t hi = bus_read(pc++);
    helper_addr = x + ((hi << 8) | lo);
}

void Cpu6502::addr_ABY() {
    uint16_t lo = bus_read(pc++);
    uint16_t hi = bus_read(pc++);
    helper_addr = y + ((hi << 8) | lo);
}

void Cpu6502::addr_IND() {
    uint16_t lo = bus_read(pc++);
    uint16_t hi = bus_read(pc++);
    uint16_t addr = ((hi << 8) | lo);
    lo = bus_read(addr);
    if ((addr & 0x00FF) == 0x00FF)
        hi = bus_read(addr & 0xFF00);
    else
        hi = bus_read(addr + 1);
    helper_addr = ((hi << 8) | lo);
}

void Cpu6502::addr_IZX() {
    uint16_t off = bus_read(pc++);
    uint16_t lo = bus_read((off + x) & 0x00FF);
    uint16_t hi = bus_read((off + x + 1) & 0x00FF);
    helper_addr = ((hi << 8) | lo);
}

void Cpu6502::addr_IZY() {
    uint16_t off = bus_read(pc++);
    uint16_t lo = bus_read((off) & 0x00FF);
    uint16_t hi = bus_read((off + 1) & 0x00FF);
    helper_addr = ((hi << 8) | lo) + y;
}

// ============================================================
// Instructions
// ============================================================

// --- Access ---
void Cpu6502::inst_LDA() { a = fetch_operand(); set_flag(1, a == 0); set_flag(7, a & 0x80); }
void Cpu6502::inst_STA() { store_operand(a); }
void Cpu6502::inst_LDX() { x = fetch_operand(); set_flag(1, x == 0); set_flag(7, x & 0x80); }
void Cpu6502::inst_STX() { store_operand(x); }
void Cpu6502::inst_LDY() { y = fetch_operand(); set_flag(1, y == 0); set_flag(7, y & 0x80); }
void Cpu6502::inst_STY() { store_operand(y); }

// --- Transfer ---
void Cpu6502::inst_TAX() { x = a; set_flag(1, x == 0); set_flag(7, x & 0x80); }
void Cpu6502::inst_TXA() { a = x; set_flag(1, a == 0); set_flag(7, a & 0x80); }
void Cpu6502::inst_TAY() { y = a; set_flag(1, y == 0); set_flag(7, y & 0x80); }
void Cpu6502::inst_TYA() { a = y; set_flag(1, a == 0); set_flag(7, a & 0x80); }

// --- Arithmetic ---
void Cpu6502::inst_ADC() {
    uint8_t operand = fetch_operand();
    uint16_t sum = a + operand + get_flag(0);
    set_flag(0, sum > 0xFF);
    sum &= 0xFF;
    set_flag(1, sum == 0);
    set_flag(6, 0x80 & (sum ^ a) & (sum ^ operand));
    set_flag(7, sum & 0x80);
    a = (uint8_t)sum;
}

void Cpu6502::inst_SBC() {
    uint8_t operand = ~fetch_operand();
    uint16_t sum = a + operand + get_flag(0);
    set_flag(0, sum > 0xFF);
    sum &= 0xFF;
    set_flag(1, sum == 0);
    set_flag(6, 0x80 & (sum ^ a) & (sum ^ operand));
    set_flag(7, sum & 0x80);
    a = (uint8_t)sum;
}

void Cpu6502::inst_INC() { uint8_t v = fetch_operand() + 1; store_operand(v); set_flag(1, v == 0); set_flag(7, v & 0x80); }
void Cpu6502::inst_DEC() { uint8_t v = fetch_operand() - 1; store_operand(v); set_flag(1, v == 0); set_flag(7, v & 0x80); }
void Cpu6502::inst_INX() { x++; set_flag(1, x == 0); set_flag(7, x & 0x80); }
void Cpu6502::inst_DEX() { x--; set_flag(1, x == 0); set_flag(7, x & 0x80); }
void Cpu6502::inst_INY() { y++; set_flag(1, y == 0); set_flag(7, y & 0x80); }
void Cpu6502::inst_DEY() { y--; set_flag(1, y == 0); set_flag(7, y & 0x80); }

// --- Shift ---
void Cpu6502::inst_ASL() { uint8_t v = fetch_operand(); set_flag(0, v & 0x80); v <<= 1; store_operand(v); set_flag(1, v == 0); set_flag(7, v & 0x80); }
void Cpu6502::inst_LSR() { uint8_t v = fetch_operand(); set_flag(0, v & 0x01); v >>= 1; store_operand(v); set_flag(1, v == 0); set_flag(7, v & 0x80); }
void Cpu6502::inst_ROL() { uint8_t v = fetch_operand(); uint8_t c = get_flag(0); set_flag(0, v & 0x80); v = (v << 1) | (c & 1); store_operand(v); set_flag(1, v == 0); set_flag(7, v & 0x80); }
void Cpu6502::inst_ROR() { uint8_t v = fetch_operand(); uint8_t c = get_flag(0); set_flag(0, v & 0x01); v = (v >> 1) | (c << 7); store_operand(v); set_flag(1, v == 0); set_flag(7, v & 0x80); }

// --- Bitwise ---
void Cpu6502::inst_AND() { a &= fetch_operand(); set_flag(1, a == 0); set_flag(7, a & 0x80); }
void Cpu6502::inst_ORA() { a |= fetch_operand(); set_flag(1, a == 0); set_flag(7, a & 0x80); }
void Cpu6502::inst_EOR() { a ^= fetch_operand(); set_flag(1, a == 0); set_flag(7, a & 0x80); }
void Cpu6502::inst_BIT() { uint8_t v = fetch_operand(); set_flag(1, (a & v) == 0); set_flag(7, v & 0x80); set_flag(6, v & 0x40); }

// --- Compare ---
void Cpu6502::inst_CMP() { uint8_t v = fetch_operand(); set_flag(0, a >= v); set_flag(1, a == v); set_flag(7, 0x80 & (a - v)); }
void Cpu6502::inst_CPX() { uint8_t v = fetch_operand(); set_flag(0, x >= v); set_flag(1, x == v); set_flag(7, 0x80 & (x - v)); }
void Cpu6502::inst_CPY() { uint8_t v = fetch_operand(); set_flag(0, y >= v); set_flag(1, y == v); set_flag(7, 0x80 & (y - v)); }

// --- Branch ---
void Cpu6502::inst_BCC() { if (!get_flag(0)) { pc += helper_addr; remain_cycles++; } }
void Cpu6502::inst_BCS() { if (get_flag(0))  { pc += helper_addr; remain_cycles++; } }
void Cpu6502::inst_BEQ() { if (get_flag(1))  { pc += helper_addr; remain_cycles++; } }
void Cpu6502::inst_BNE() { if (!get_flag(1)) { pc += helper_addr; remain_cycles++; } }
void Cpu6502::inst_BPL() { if (!get_flag(7)) { pc += helper_addr; remain_cycles++; } }
void Cpu6502::inst_BMI() { if (get_flag(7))  { pc += helper_addr; remain_cycles++; } }
void Cpu6502::inst_BVC() { if (!get_flag(6)) { pc += helper_addr; remain_cycles++; } }
void Cpu6502::inst_BVS() { if (get_flag(6))  { pc += helper_addr; remain_cycles++; } }

// --- Jump ---
void Cpu6502::inst_JMP() { pc = helper_addr; }
void Cpu6502::inst_JSR() {
    pc--;
    stack_push((pc >> 8) & 0xFF);
    stack_push(pc & 0xFF);
    pc = helper_addr;
}
void Cpu6502::inst_RTS() {
    pc = stack_pop();
    pc |= (stack_pop() << 8);
    pc++;
}
void Cpu6502::inst_BRK() {
    pc++;
    set_flag(2, 1);
    stack_push((pc >> 8) & 0xFF);
    stack_push(pc & 0xFF);
    set_flag(4, 1);
    stack_push(p.reg);
    set_flag(4, 0);
    uint16_t lo = bus_read(0xFFFE);
    uint16_t hi = bus_read(0xFFFF);
    pc = (hi << 8) | lo;
}
void Cpu6502::inst_RTI() {
    p.reg = stack_pop();
    set_flag(4, 0);
    set_flag(5, 0);
    pc = stack_pop();
    pc |= (stack_pop() << 8);
}

// --- Stack ---
void Cpu6502::inst_PHA() { stack_push(a); }
void Cpu6502::inst_PLA() { a = stack_pop(); set_flag(1, a == 0); set_flag(7, a & 0x80); }
void Cpu6502::inst_PHP() { uint8_t pr = p.reg; pr |= 0x30; stack_push(pr); }
void Cpu6502::inst_PLP() { p.reg = stack_pop(); set_flag(5, 1); }
void Cpu6502::inst_TXS() { sp = x; }
void Cpu6502::inst_TSX() { x = sp; set_flag(1, x == 0); set_flag(7, x & 0x80); }

// --- Flags ---
void Cpu6502::inst_CLC() { set_flag(0, 0); }
void Cpu6502::inst_SEC() { set_flag(0, 1); }
void Cpu6502::inst_CLI() { set_flag(2, 0); }
void Cpu6502::inst_SEI() { set_flag(2, 1); }
void Cpu6502::inst_CLD() { set_flag(3, 0); }
void Cpu6502::inst_SED() { set_flag(3, 1); }
void Cpu6502::inst_CLV() { set_flag(6, 0); }

// --- Other ---
void Cpu6502::inst_NOP() {}
void Cpu6502::inst_XXX() { /* invalid opcode — treated as NOP for NSF compatibility */ }

// --- Unofficial ---
void Cpu6502::inst_ASO() { uint8_t v = fetch_operand(); set_flag(0, v & 0x80); v <<= 1; store_operand(v); a |= v; set_flag(1, a == 0); set_flag(7, a & 0x80); }
void Cpu6502::inst_RLA() { uint8_t v = fetch_operand(); uint8_t c = get_flag(0); set_flag(0, v & 0x80); v = (v << 1) | (c & 1); store_operand(v); a &= v; set_flag(1, a == 0); set_flag(7, a & 0x80); }
void Cpu6502::inst_LSE() { uint8_t v = fetch_operand(); set_flag(0, v & 0x01); v >>= 1; store_operand(v); a ^= v; set_flag(1, a == 0); set_flag(7, a & 0x80); }
void Cpu6502::inst_RRA() {
    uint8_t v = fetch_operand(); uint8_t c = get_flag(0);
    set_flag(0, v & 0x01); v = (v >> 1) | (c << 7); store_operand(v);
    uint16_t sum = a + v + get_flag(0);
    set_flag(0, sum > 0xFF); set_flag(1, (sum & 0xFF) == 0);
    set_flag(6, 0x80 & (sum ^ a) & (sum ^ v)); set_flag(7, sum & 0x80);
    a = sum & 0xFF;
}
void Cpu6502::inst_AXS() { store_operand(a & x); }
void Cpu6502::inst_AXA() { uint8_t val = a & x & ((helper_addr >> 8) + 1); store_operand(val); }
void Cpu6502::inst_LAX() { a = fetch_operand(); x = a; set_flag(1, a == 0); set_flag(7, a & 0x80); }
void Cpu6502::inst_DCM() { uint8_t v = fetch_operand() - 1; store_operand(v); set_flag(0, a >= v); set_flag(1, a == v); set_flag(7, 0x80 & (a - v)); }
void Cpu6502::inst_INS() {
    uint8_t v = fetch_operand() + 1; store_operand(v);
    uint8_t op = ~v; uint16_t sum = a + op + get_flag(0);
    set_flag(0, sum > 0xFF); set_flag(1, (sum & 0xFF) == 0);
    set_flag(6, 0x80 & (sum ^ a) & (sum ^ op)); set_flag(7, sum & 0x80);
    a = sum & 0xFF;
}
void Cpu6502::inst_NII() { /* unofficial NOP */ }

// ============================================================
// Opcode Table
// ============================================================

#define OP(inst, addr, cyc) { &Cpu6502::addr_##addr, &Cpu6502::inst_##inst, cyc }

const Cpu6502::Operation Cpu6502::op_table[256] = {
    OP( BRK, IMP, 7 ), OP( ORA, IZX, 6 ), OP( XXX, IMP, 2 ), OP( ASO, IZX, 8 ),
    OP( NOP, ZP0, 3 ), OP( ORA, ZP0, 3 ), OP( ASL, ZP0, 5 ), OP( ASO, ZP0, 5 ),
    OP( PHP, IMP, 3 ), OP( ORA, IMM, 2 ), OP( ASL, IMP, 2 ), OP( XXX, IMP, 2 ),
    OP( NOP, ABS, 4 ), OP( ORA, ABS, 4 ), OP( ASL, ABS, 6 ), OP( ASO, ABS, 6 ),
    OP( BPL, REL, 2 ), OP( ORA, IZY, 5 ), OP( XXX, IMP, 2 ), OP( ASO, IZY, 8 ),
    OP( NOP, ZPX, 4 ), OP( ORA, ZPX, 4 ), OP( ASL, ZPX, 6 ), OP( ASO, ZPX, 6 ),
    OP( CLC, IMP, 2 ), OP( ORA, ABY, 4 ), OP( NII, IMP, 2 ), OP( ASO, ABY, 7 ),
    OP( NOP, ABX, 4 ), OP( ORA, ABX, 4 ), OP( ASL, ABX, 7 ), OP( ASO, ABX, 7 ),
    OP( JSR, ABS, 6 ), OP( AND, IZX, 6 ), OP( XXX, IMP, 2 ), OP( RLA, IZX, 8 ),
    OP( BIT, ZP0, 3 ), OP( AND, ZP0, 3 ), OP( ROL, ZP0, 5 ), OP( RLA, ZP0, 5 ),
    OP( PLP, IMP, 4 ), OP( AND, IMM, 2 ), OP( ROL, IMP, 2 ), OP( XXX, IMP, 2 ),
    OP( BIT, ABS, 4 ), OP( AND, ABS, 2 ), OP( ROL, ABS, 6 ), OP( RLA, ABS, 6 ),
    OP( BMI, REL, 2 ), OP( AND, IZY, 5 ), OP( XXX, IMP, 2 ), OP( RLA, IZY, 8 ),
    OP( NOP, ZPX, 4 ), OP( AND, ZPX, 4 ), OP( ROL, ZPX, 6 ), OP( RLA, ZPX, 6 ),
    OP( SEC, IMP, 2 ), OP( AND, ABY, 4 ), OP( NII, IMP, 2 ), OP( RLA, ABY, 7 ),
    OP( NOP, ABX, 4 ), OP( AND, ABX, 4 ), OP( ROL, ABX, 7 ), OP( RLA, ABX, 7 ),
    OP( RTI, IMP, 6 ), OP( EOR, IZX, 6 ), OP( XXX, IMP, 2 ), OP( LSE, IZX, 8 ),
    OP( NOP, ZP0, 3 ), OP( EOR, ZP0, 3 ), OP( LSR, ZP0, 5 ), OP( LSE, ZP0, 5 ),
    OP( PHA, IMP, 3 ), OP( EOR, IMM, 2 ), OP( LSR, IMP, 2 ), OP( XXX, IMP, 2 ),
    OP( JMP, ABS, 3 ), OP( EOR, ABS, 4 ), OP( LSR, ABS, 6 ), OP( LSE, ABS, 6 ),
    OP( BVC, REL, 2 ), OP( EOR, IZY, 5 ), OP( XXX, IMP, 2 ), OP( LSE, IZY, 8 ),
    OP( NOP, ZPX, 4 ), OP( EOR, ZPX, 4 ), OP( LSR, ZPX, 6 ), OP( LSE, ZPX, 6 ),
    OP( CLI, IMP, 2 ), OP( EOR, ABY, 4 ), OP( NII, IMP, 2 ), OP( LSE, ABY, 7 ),
    OP( NOP, ABX, 4 ), OP( EOR, ABX, 4 ), OP( LSR, ABX, 7 ), OP( LSE, ABX, 7 ),
    OP( RTS, IMP, 6 ), OP( ADC, IZX, 6 ), OP( XXX, IMP, 2 ), OP( RRA, IZX, 8 ),
    OP( NOP, ZP0, 3 ), OP( ADC, ZP0, 3 ), OP( ROR, ZP0, 5 ), OP( RRA, ZP0, 5 ),
    OP( PLA, IMP, 4 ), OP( ADC, IMM, 2 ), OP( ROR, IMP, 2 ), OP( XXX, IMP, 2 ),
    OP( JMP, IND, 5 ), OP( ADC, ABS, 4 ), OP( ROR, ABS, 6 ), OP( RRA, ABS, 6 ),
    OP( BVS, REL, 2 ), OP( ADC, IZY, 5 ), OP( XXX, IMP, 2 ), OP( RRA, IZY, 8 ),
    OP( NOP, ZPX, 4 ), OP( ADC, ZPX, 4 ), OP( ROR, ZPX, 6 ), OP( RRA, ZPX, 6 ),
    OP( SEI, IMP, 2 ), OP( ADC, ABY, 4 ), OP( NII, IMP, 2 ), OP( RRA, ABY, 7 ),
    OP( NOP, ABX, 4 ), OP( ADC, ABX, 4 ), OP( ROR, ABX, 7 ), OP( RRA, ABX, 7 ),
    OP( NII, IMM, 2 ), OP( STA, IZX, 6 ), OP( XXX, IMP, 2 ), OP( AXS, IZX, 6 ),
    OP( STY, ZP0, 3 ), OP( STA, ZP0, 3 ), OP( STX, ZP0, 3 ), OP( AXS, ZP0, 3 ),
    OP( DEY, IMP, 2 ), OP( XXX, IMP, 2 ), OP( TXA, IMP, 2 ), OP( XXX, IMP, 2 ),
    OP( STY, ABS, 4 ), OP( STA, ABS, 4 ), OP( STX, ABS, 4 ), OP( AXS, ABS, 4 ),
    OP( BCC, REL, 2 ), OP( STA, IZY, 6 ), OP( XXX, IMP, 2 ), OP( AXA, IZY, 6 ),
    OP( STY, ZPX, 4 ), OP( STA, ZPX, 4 ), OP( STX, ZPY, 4 ), OP( AXS, ZPY, 4 ),
    OP( TYA, IMP, 2 ), OP( STA, ABY, 5 ), OP( TXS, IMP, 2 ), OP( AXA, ABY, 5 ),
    OP( XXX, IMP, 2 ), OP( STA, ABX, 5 ), OP( XXX, IMP, 2 ), OP( XXX, IMP, 2 ),
    OP( LDY, IMM, 2 ), OP( LDA, IZX, 6 ), OP( LDX, IMM, 2 ), OP( LAX, IZX, 6 ),
    OP( LDY, ZP0, 3 ), OP( LDA, ZP0, 3 ), OP( LDX, ZP0, 3 ), OP( LAX, ZP0, 3 ),
    OP( TAY, IMP, 2 ), OP( LDA, IMM, 2 ), OP( TAX, IMP, 2 ), OP( XXX, IMP, 2 ),
    OP( LDY, ABS, 4 ), OP( LDA, ABS, 4 ), OP( LDX, ABS, 4 ), OP( LAX, ABS, 4 ),
    OP( BCS, REL, 2 ), OP( LDA, IZY, 5 ), OP( XXX, IMP, 2 ), OP( LAX, IZY, 5 ),
    OP( LDY, ZPX, 4 ), OP( LDA, ZPX, 4 ), OP( LDX, ZPY, 4 ), OP( LAX, ZPY, 4 ),
    OP( CLV, IMP, 2 ), OP( LDA, ABY, 4 ), OP( TSX, IMP, 2 ), OP( XXX, IMP, 2 ),
    OP( LDY, ABX, 4 ), OP( LDA, ABX, 4 ), OP( LDX, ABY, 4 ), OP( LAX, ABY, 4 ),
    OP( CPY, IMM, 2 ), OP( CMP, IZX, 6 ), OP( XXX, IMP, 2 ), OP( DCM, IZX, 8 ),
    OP( CPY, ZP0, 3 ), OP( CMP, ZP0, 3 ), OP( DEC, ZP0, 5 ), OP( DCM, ZP0, 5 ),
    OP( INY, IMP, 2 ), OP( CMP, IMM, 2 ), OP( DEX, IMP, 2 ), OP( XXX, IMP, 2 ),
    OP( CPY, ABS, 4 ), OP( CMP, ABS, 4 ), OP( DEC, ABS, 6 ), OP( DCM, ABS, 6 ),
    OP( BNE, REL, 2 ), OP( CMP, IZY, 5 ), OP( XXX, IMP, 2 ), OP( DCM, IZY, 8 ),
    OP( NII, ZPX, 4 ), OP( CMP, ZPX, 4 ), OP( DEC, ZPX, 6 ), OP( DCM, ZPX, 6 ),
    OP( CLD, IMP, 2 ), OP( CMP, ABY, 4 ), OP( NII, IMP, 2 ), OP( DCM, ABY, 7 ),
    OP( NII, ABX, 4 ), OP( CMP, ABX, 4 ), OP( DEC, ABX, 7 ), OP( DCM, ABX, 7 ),
    OP( CPX, IMM, 2 ), OP( SBC, IZX, 6 ), OP( XXX, IMP, 2 ), OP( INS, IZX, 8 ),
    OP( CPX, ZP0, 3 ), OP( SBC, ZP0, 3 ), OP( INC, ZP0, 5 ), OP( INS, ZP0, 5 ),
    OP( INX, IMP, 2 ), OP( SBC, IMM, 2 ), OP( NII, IMP, 2 ), OP( SBC, IMM, 2 ),
    OP( CPX, ABS, 4 ), OP( SBC, ABS, 4 ), OP( INC, ABS, 6 ), OP( INS, ABS, 6 ),
    OP( BEQ, REL, 2 ), OP( SBC, IZY, 5 ), OP( XXX, IMP, 2 ), OP( INS, IZY, 8 ),
    OP( NII, ZPX, 4 ), OP( SBC, ZPX, 4 ), OP( INC, ZPX, 6 ), OP( INS, ZPX, 6 ),
    OP( SED, IMP, 2 ), OP( SBC, ABY, 4 ), OP( NII, IMP, 2 ), OP( INS, ABY, 7 ),
    OP( NII, ABX, 4 ), OP( SBC, ABX, 4 ), OP( INC, ABX, 7 ), OP( INS, ABX, 7 )
};

#undef OP

// ============================================================
// Execution
// ============================================================

bool Cpu6502::clock() {
    if (remain_cycles > 0) {
        goto TICK;
    }

    // Handle pending interrupts
    if (nmi_pending) {
        stack_push((pc >> 8) & 0xFF);
        stack_push(pc & 0xFF);
        set_flag(4, 0);
        set_flag(5, 1);
        set_flag(2, 1);
        stack_push(p.reg);
        uint16_t lo = bus_read(0xFFFA);
        uint16_t hi = bus_read(0xFFFB);
        pc = (hi << 8) | lo;
        remain_cycles += 8;
        nmi_pending = false;
    } else if (irq_pending && !get_flag(2)) {
        stack_push((pc >> 8) & 0xFF);
        stack_push(pc & 0xFF);
        set_flag(4, 0);
        set_flag(5, 1);
        set_flag(2, 1);
        stack_push(p.reg);
        uint16_t lo = bus_read(0xFFFE);
        uint16_t hi = bus_read(0xFFFF);
        pc = (hi << 8) | lo;
        remain_cycles += 7;
        irq_pending = false;
    } else {
        // Fetch and execute next instruction
        uint8_t opcode = bus_read(pc++);
        const Operation& op = op_table[opcode];

        implied_flag = false;
        (this->*op.addressing)();
        (this->*op.instruction)();
        remain_cycles = op.cycles;
    }

TICK:
    --remain_cycles;
    cycle_count++;
    return remain_cycles == 0;
}

uint32_t Cpu6502::run_until_rts(int max_cycles) {
    uint32_t start = cycle_count;
    uint8_t entry_sp = sp;  // Stack pointer at entry

    while (cycle_count - start < (uint32_t)max_cycles) {
        uint8_t opcode = bus_read(pc);

        // Only break on RTS when stack has unwound to entry level
        if (opcode == 0x60 && !nmi_pending && !irq_pending && sp + 2 >= entry_sp) {
            clock();
            while (remain_cycles > 0) clock();
            break;
        }
        clock();
    }
    return cycle_count - start;
}

void Cpu6502::reset() {
    uint16_t lo = bus_read(0xFFFC);
    uint16_t hi = bus_read(0xFFFD);
    pc = (hi << 8) | lo;
    sp = 0xFD;
    p.reg = 0x34;
    a = x = y = 0;
    remain_cycles = 8;
    nmi_pending = irq_pending = false;
}

void Cpu6502::nmi() { nmi_pending = true; }
void Cpu6502::irq() { irq_pending = true; }
