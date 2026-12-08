// A small two-pass 6502 assembler and disassembler for the demo's sample
// programs. It covers the official instruction set and the syntax the samples
// use: labels ("name:"), constants ("NAME = $10"), ".byte", comments (";"),
// numbers as $hex, %binary, decimal or 'c', and <expr / >expr for low/high bytes.

const SIZE = { imp: 1, acc: 1, imm: 2, zp: 2, zpx: 2, zpy: 2, rel: 2, izx: 2, izy: 2, abs: 3, abx: 3, aby: 3, ind: 3 };

// mnemonic -> { mode: opcode }
const OPS = {};

// The eight "group one" modes, in the order of the opcode lists below.
const GROUP = ['imm', 'zp', 'zpx', 'abs', 'abx', 'aby', 'izx', 'izy'];
function group(mn, codes) {
    OPS[mn] = {};
    GROUP.forEach((mode, i) => { if (codes[i] !== null) OPS[mn][mode] = codes[i]; });
}
group('ADC', [0x69, 0x65, 0x75, 0x6D, 0x7D, 0x79, 0x61, 0x71]);
group('AND', [0x29, 0x25, 0x35, 0x2D, 0x3D, 0x39, 0x21, 0x31]);
group('CMP', [0xC9, 0xC5, 0xD5, 0xCD, 0xDD, 0xD9, 0xC1, 0xD1]);
group('EOR', [0x49, 0x45, 0x55, 0x4D, 0x5D, 0x59, 0x41, 0x51]);
group('LDA', [0xA9, 0xA5, 0xB5, 0xAD, 0xBD, 0xB9, 0xA1, 0xB1]);
group('ORA', [0x09, 0x05, 0x15, 0x0D, 0x1D, 0x19, 0x01, 0x11]);
group('SBC', [0xE9, 0xE5, 0xF5, 0xED, 0xFD, 0xF9, 0xE1, 0xF1]);
group('STA', [null, 0x85, 0x95, 0x8D, 0x9D, 0x99, 0x81, 0x91]);

Object.assign(OPS, {
    ASL: { acc: 0x0A, zp: 0x06, zpx: 0x16, abs: 0x0E, abx: 0x1E },
    LSR: { acc: 0x4A, zp: 0x46, zpx: 0x56, abs: 0x4E, abx: 0x5E },
    ROL: { acc: 0x2A, zp: 0x26, zpx: 0x36, abs: 0x2E, abx: 0x3E },
    ROR: { acc: 0x6A, zp: 0x66, zpx: 0x76, abs: 0x6E, abx: 0x7E },
    BIT: { zp: 0x24, abs: 0x2C },
    CPX: { imm: 0xE0, zp: 0xE4, abs: 0xEC },
    CPY: { imm: 0xC0, zp: 0xC4, abs: 0xCC },
    DEC: { zp: 0xC6, zpx: 0xD6, abs: 0xCE, abx: 0xDE },
    INC: { zp: 0xE6, zpx: 0xF6, abs: 0xEE, abx: 0xFE },
    JMP: { abs: 0x4C, ind: 0x6C },
    JSR: { abs: 0x20 },
    LDX: { imm: 0xA2, zp: 0xA6, zpy: 0xB6, abs: 0xAE, aby: 0xBE },
    LDY: { imm: 0xA0, zp: 0xA4, zpx: 0xB4, abs: 0xAC, abx: 0xBC },
    STX: { zp: 0x86, zpy: 0x96, abs: 0x8E },
    STY: { zp: 0x84, zpx: 0x94, abs: 0x8C },
});

for (const [mn, code] of Object.entries({
    BCC: 0x90, BCS: 0xB0, BEQ: 0xF0, BMI: 0x30, BNE: 0xD0, BPL: 0x10, BVC: 0x50, BVS: 0x70,
})) OPS[mn] = { rel: code };

for (const [mn, code] of Object.entries({
    BRK: 0x00, CLC: 0x18, CLD: 0xD8, CLI: 0x58, CLV: 0xB8, DEX: 0xCA, DEY: 0x88, INX: 0xE8, INY: 0xC8,
    NOP: 0xEA, PHA: 0x48, PHP: 0x08, PLA: 0x68, PLP: 0x28, RTI: 0x40, RTS: 0x60, SEC: 0x38, SED: 0xF8,
    SEI: 0x78, TAX: 0xAA, TAY: 0xA8, TSX: 0xBA, TXA: 0x8A, TXS: 0x9A, TYA: 0x98,
})) OPS[mn] = { imp: code };

// opcode -> { mn, mode }, for the disassembler
const DECODE = new Array(256).fill(null);
for (const [mn, modes] of Object.entries(OPS)) {
    for (const [mode, code] of Object.entries(modes)) DECODE[code] = { mn, mode };
}

const hex = (value, digits) => '$' + value.toString(16).toUpperCase().padStart(digits, '0');

// --------------------------------------------------------------- expressions

function parseTerm(text, symbols) {
    const t = text.trim();
    let m;
    if ((m = t.match(/^\$([0-9a-f]+)$/i))) return parseInt(m[1], 16);
    if ((m = t.match(/^%([01]+)$/))) return parseInt(m[1], 2);
    if ((m = t.match(/^\d+$/))) return parseInt(t, 10);
    if ((m = t.match(/^'(.)'$/))) return m[1].charCodeAt(0);
    if (/^[a-z_][a-z0-9_]*$/i.test(t)) return symbols.has(t) ? symbols.get(t) : undefined;
    throw new Error(`can't read "${t}"`);
}

// value of "term", "term+term", "<expr" or ">expr"; undefined if a symbol is not known yet
function evaluate(text, symbols) {
    const t = text.trim();
    if (t.startsWith('<') || t.startsWith('>')) {
        const v = evaluate(t.slice(1), symbols);
        if (v === undefined) return undefined;
        return t[0] === '<' ? v & 0xFF : (v >> 8) & 0xFF;
    }
    const parts = t.split(/(?=[+-])/);
    let total = 0;
    for (const part of parts) {
        const sign = part.startsWith('-') ? -1 : 1;
        const v = parseTerm(part.replace(/^[+-]/, ''), symbols);
        if (v === undefined) return undefined;
        total += sign * v;
    }
    return total;
}

// ----------------------------------------------------------------- operands

function parseOperand(text) {
    const t = text.trim();
    let m;
    if (t === '') return { kind: 'none' };
    if (/^a$/i.test(t)) return { kind: 'acc' };
    if ((m = t.match(/^#(.+)$/))) return { kind: 'imm', expr: m[1] };
    if ((m = t.match(/^\((.+),\s*x\)$/i))) return { kind: 'izx', expr: m[1] };
    if ((m = t.match(/^\((.+)\)\s*,\s*y$/i))) return { kind: 'izy', expr: m[1] };
    if ((m = t.match(/^\((.+)\)$/))) return { kind: 'ind', expr: m[1] };
    if ((m = t.match(/^(.+),\s*x$/i))) return { kind: 'x', expr: m[1] };
    if ((m = t.match(/^(.+),\s*y$/i))) return { kind: 'y', expr: m[1] };
    return { kind: 'direct', expr: t };
}

function chooseMode(mn, operand, value) {
    const modes = OPS[mn];
    const small = value !== undefined && value >= 0 && value <= 0xFF;
    const pick = (...options) => options.find(mode => mode in modes);
    let mode;
    switch (operand.kind) {
        case 'none': mode = pick('imp', 'acc'); break;
        case 'acc': mode = pick('acc'); break;
        case 'imm': mode = pick('imm'); break;
        case 'izx': mode = pick('izx'); break;
        case 'izy': mode = pick('izy'); break;
        case 'ind': mode = pick('ind'); break;
        case 'x': mode = small ? pick('zpx', 'abx') : pick('abx'); break;
        case 'y': mode = small ? pick('zpy', 'aby') : pick('aby'); break;
        default: mode = 'rel' in modes ? 'rel' : small ? pick('zp', 'abs') : pick('abs');
    }
    if (!mode) throw new Error(`${mn} can't take that operand`);
    return mode;
}

// --------------------------------------------------------------- assembler

/**
 * Assemble `source` to run at `origin`.
 * Returns { bytes, origin, lines: [{ line, address, size }], lineAt(address) }.
 * Throws an Error naming the line on the first problem.
 */
export function assemble(source, origin = 0x0600) {
    const symbols = new Map();
    const statements = [];

    // pass 1: labels, constants, and the size of every statement
    let pc = origin;
    source.split('\n').forEach((raw, index) => {
        const lineNo = index + 1;
        const fail = message => { throw new Error(`line ${lineNo}: ${message}`); };
        let text = raw.replace(/;.*$/, '').trim();
        let m;
        try {
            if ((m = text.match(/^([a-z_][a-z0-9_]*)\s*=\s*(.+)$/i))) {
                const value = evaluate(m[2], symbols);
                if (value === undefined) fail(`constant "${m[1]}" uses something not defined yet`);
                symbols.set(m[1], value);
                return;
            }
            if ((m = text.match(/^([a-z_][a-z0-9_]*):\s*(.*)$/i))) {
                if (symbols.has(m[1])) fail(`"${m[1]}" is defined twice`);
                symbols.set(m[1], pc);
                text = m[2];
            }
            if (text === '') return;
            if ((m = text.match(/^\.byte\s+(.+)$/i))) {
                const items = m[1].split(',');
                statements.push({ lineNo, address: pc, kind: 'byte', items });
                pc += items.length;
                return;
            }
            const [, mnRaw, rest = ''] = text.match(/^([a-z]{3})\b\s*(.*)$/i) ?? fail(`can't read "${text}"`);
            const mn = mnRaw.toUpperCase();
            if (!OPS[mn]) fail(`unknown instruction ${mn}`);
            const operand = parseOperand(rest);
            const mode = chooseMode(mn, operand, operand.expr ? evaluate(operand.expr, symbols) : undefined);
            statements.push({ lineNo, address: pc, kind: 'op', mn, operand, mode });
            pc += SIZE[mode];
        } catch (err) {
            if (err.message.startsWith('line ')) throw err;
            fail(err.message);
        }
    });

    // pass 2: emit bytes, now that every label is known
    const bytes = new Uint8Array(pc - origin);
    const lines = [];
    for (const st of statements) {
        const fail = message => { throw new Error(`line ${st.lineNo}: ${message}`); };
        const at = st.address - origin;
        const value = expr => {
            const v = evaluate(expr, symbols);
            if (v === undefined) fail(`"${expr.trim()}" is not defined`);
            return v;
        };
        if (st.kind === 'byte') {
            st.items.forEach((item, i) => { bytes[at + i] = value(item) & 0xFF; });
            lines.push({ line: st.lineNo, address: st.address, size: st.items.length });
            continue;
        }
        bytes[at] = OPS[st.mn][st.mode];
        const size = SIZE[st.mode];
        if (size > 1) {
            let v = value(st.operand.expr);
            if (st.mode === 'rel') {
                v -= st.address + 2;
                if (v < -128 || v > 127) fail(`branch to "${st.operand.expr.trim()}" is too far (${v} bytes)`);
            } else if (size === 2 && (v < -128 || v > 0xFF)) {
                fail(`${v} doesn't fit in one byte`);
            }
            bytes[at + 1] = v & 0xFF;
            if (size === 3) bytes[at + 2] = (v >> 8) & 0xFF;
        }
        lines.push({ line: st.lineNo, address: st.address, size });
    }

    const byAddress = new Map(lines.map(l => [l.address, l.line]));
    return { bytes, origin, lines, lineAt: address => byAddress.get(address) };
}

// -------------------------------------------------------------- disassembler

/** The instruction at `address` in `memory`, as { text, size }. */
export function disassemble(memory, address) {
    const op = memory[address & 0xFFFF];
    const entry = DECODE[op];
    if (!entry) return { text: `.byte ${hex(op, 2)}   (not an official opcode)`, size: 1 };
    const lo = memory[(address + 1) & 0xFFFF];
    const word = lo | (memory[(address + 2) & 0xFFFF] << 8);
    const operand = {
        imp: '', acc: 'A', imm: `#${hex(lo, 2)}`, zp: hex(lo, 2), zpx: `${hex(lo, 2)},X`, zpy: `${hex(lo, 2)},Y`,
        abs: hex(word, 4), abx: `${hex(word, 4)},X`, aby: `${hex(word, 4)},Y`, ind: `(${hex(word, 4)})`,
        izx: `(${hex(lo, 2)},X)`, izy: `(${hex(lo, 2)}),Y`,
        rel: hex((address + 2 + (lo < 0x80 ? lo : lo - 0x100)) & 0xFFFF, 4),
    }[entry.mode];
    return { text: operand ? `${entry.mn} ${operand}` : entry.mn, size: SIZE[entry.mode] };
}

export { hex };
