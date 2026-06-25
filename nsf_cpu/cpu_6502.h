#ifndef CPU_6502_H
#define CPU_6502_H

#include <cstdint>
#include <functional>

// ============================================================
// 6502 CPU Emulator — adapted from simple-nes/core/cpu.c
// ============================================================

class Cpu6502 {
public:
    // Bus callbacks: read/write a byte at given address
    using ReadFn  = std::function<uint8_t(uint16_t addr)>;
    using WriteFn = std::function<void(uint16_t addr, uint8_t data)>;

    Cpu6502();

    // Set bus callbacks (must be set before use)
    void set_read_callback(ReadFn fn)  { bus_read_fn = fn; }
    void set_write_callback(WriteFn fn) { bus_write_fn = fn; }

    // CPU state
    void reset();          // Reset vector from $FFFC
    void nmi();            // Non-maskable interrupt
    void irq();            // Maskable interrupt

    // Execute one CPU clock cycle; returns true when an instruction completes
    bool clock();

    // Run until RTS is encountered, returns total cycles
    uint32_t run_until_rts(int max_cycles = 5000000);

    // Direct register access for NSF init convention
    void set_A(uint8_t v)  { a = v; }
    void set_X(uint8_t v)  { x = v; }
    void set_Y(uint8_t v)  { y = v; }
    void set_PC(uint16_t v) { pc = v; }
    void set_SP(uint8_t v)  { sp = v; }
    void push(uint8_t v)     { stack_push(v); }
    uint8_t pop()            { return stack_pop(); }

    uint8_t  get_A() const  { return a; }
    uint8_t  get_X() const  { return x; }
    uint8_t  get_Y() const  { return y; }
    uint16_t get_PC() const { return pc; }
    uint8_t  get_SP() const { return sp; }
    uint8_t  get_P() const  { return p.reg; }

    uint32_t total_cycles() const { return cycle_count; }

private:
    // Registers
    uint8_t  a;       // Accumulator
    uint8_t  x;       // X index
    uint8_t  y;       // Y index
    uint8_t  sp;      // Stack pointer
    uint16_t pc;       // Program counter

    union {
        uint8_t reg;
        struct {
            uint8_t c : 1; // Carry
            uint8_t z : 1; // Zero
            uint8_t i : 1; // Interrupt disable
            uint8_t d : 1; // Decimal (unused on 2A03)
            uint8_t b : 1; // Break
            uint8_t u : 1; // Unused
            uint8_t v : 1; // Overflow
            uint8_t n : 1; // Negative
        };
    } p;

    // Internal state
    uint16_t helper_addr;
    bool     implied_flag;

    // Bus callbacks
    ReadFn  bus_read_fn;
    WriteFn bus_write_fn;

    // Cycle tracking
    uint32_t cycle_count;
    int      remain_cycles;
    bool     nmi_pending;
    bool     irq_pending;

    // Internal helpers
    uint8_t bus_read(uint16_t addr);
    void    bus_write(uint16_t addr, uint8_t data);
    uint8_t fetch_operand();
    void    store_operand(uint8_t val);
    void    stack_push(uint8_t val);
    uint8_t stack_pop();
    void    set_flag(int flag, bool v);
    bool    get_flag(int flag);

    // Addressing modes
    void addr_IMP();
    void addr_IMM();
    void addr_ZP0();
    void addr_ZPX();
    void addr_ZPY();
    void addr_REL();
    void addr_ABS();
    void addr_ABX();
    void addr_ABY();
    void addr_IND();
    void addr_IZX();
    void addr_IZY();

    // Instructions (official)
    void inst_LDA(); void inst_STA(); void inst_LDX(); void inst_STX();
    void inst_LDY(); void inst_STY();
    void inst_TAX(); void inst_TXA(); void inst_TAY(); void inst_TYA();
    void inst_ADC(); void inst_SBC(); void inst_INC(); void inst_DEC();
    void inst_INX(); void inst_DEX(); void inst_INY(); void inst_DEY();
    void inst_ASL(); void inst_LSR(); void inst_ROL(); void inst_ROR();
    void inst_AND(); void inst_ORA(); void inst_EOR(); void inst_BIT();
    void inst_CMP(); void inst_CPX(); void inst_CPY();
    void inst_BCC(); void inst_BCS(); void inst_BEQ(); void inst_BNE();
    void inst_BPL(); void inst_BMI(); void inst_BVC(); void inst_BVS();
    void inst_JMP(); void inst_JSR(); void inst_RTS(); void inst_BRK();
    void inst_RTI();
    void inst_PHA(); void inst_PLA(); void inst_PHP(); void inst_PLP();
    void inst_TXS(); void inst_TSX();
    void inst_CLC(); void inst_SEC(); void inst_CLI(); void inst_SEI();
    void inst_CLD(); void inst_SED(); void inst_CLV();
    void inst_NOP(); void inst_XXX();

    // Unofficial opcodes
    void inst_ASO(); void inst_RLA(); void inst_LSE(); void inst_RRA();
    void inst_AXS(); void inst_AXA(); void inst_LAX(); void inst_DCM();
    void inst_INS(); void inst_NII();

    // Opcode table entry
    struct Operation {
        void (Cpu6502::*addressing)(void);
        void (Cpu6502::*instruction)(void);
        uint8_t cycles;
    };

    static const Operation op_table[256];
};

#endif // CPU_6502_H
