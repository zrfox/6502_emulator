#pragma once
#include <cstdint>

// The standard NES controller: an 8-bit parallel-in / serial-out shift register (a 4021).
//
// Writing 1 to $4016 bit 0 ("strobe") keeps loading the current buttons into the register; while
// strobe is high every read returns the A button. Writing 0 freezes the register, and each read
// then returns the next button, in this order:
//   A, B, Select, Start, Up, Down, Left, Right
// After all 8 have been read, an official controller returns 1 for every further read.
class Controller
{
public:
    enum Button : uint8_t
    {
        A      = 0x01,
        B      = 0x02,
        Select = 0x04,
        Start  = 0x08,
        Up     = 0x10,
        Down   = 0x20,
        Left   = 0x40,
        Right  = 0x80,
    };

    // which buttons are held right now (OR of Button values). Takes effect on the next strobe.
    void setButtons(uint8_t buttons) { m_buttons = buttons; if (m_strobe) m_shift = m_buttons; }
    uint8_t buttons() const { return m_buttons; }

    void writeStrobe(uint8_t value)
    {
        m_strobe = (value & 1) != 0;
        if (m_strobe)
            m_shift = m_buttons;
    }

    // returns the next bit (0 or 1) in bit 0
    uint8_t read()
    {
        if (m_strobe)
            return m_buttons & 1;
        uint8_t bit = m_shift & 1;
        m_shift = static_cast<uint8_t>((m_shift >> 1) | 0x80);   // shifts in 1s
        return bit;
    }

private:
    uint8_t m_buttons = 0;
    uint8_t m_shift = 0;
    bool    m_strobe = false;
};
