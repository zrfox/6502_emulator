// Drives the C++ CPU core (compiled to cpu6502.wasm) from the page.
// The page shares the CPU's 64 KB memory with the WebAssembly module, so the
// screen, keyboard byte and memory viewer read and write it directly.

import createCpu6502 from './cpu6502.js';
import { assemble, disassemble, hex } from './assembler.js';
import { PROGRAMS } from './programs.js';

const ORIGIN = 0x0600;
const SCREEN = 0x0200;

// 16 colors for the low 4 bits of a screen byte
const PALETTE = [
    '#000000', '#ffffff', '#e0464a', '#5ed4c8', '#a35ad6', '#56c45a', '#3d4fd8', '#f1e25a',
    '#e48a38', '#8a5a2c', '#f39a9a', '#454545', '#7a7a7a', '#a8f19e', '#8aa6ff', '#bdbdbd',
].map(h => [parseInt(h.slice(1, 3), 16), parseInt(h.slice(3, 5), 16), parseInt(h.slice(5, 7), 16)]);

// the flags that are real CPU state, as [label, bit, meaning]
const FLAGS = [
    ['N', 0x80, 'Negative'], ['V', 0x40, 'Overflow'], ['D', 0x08, 'Decimal'],
    ['I', 0x04, 'Interrupt disable'], ['Z', 0x02, 'Zero'], ['C', 0x01, 'Carry'],
];

// keys the programs understand, written to $FF as lowercase ASCII
const KEY_ALIASES = { ArrowUp: 'w', ArrowDown: 's', ArrowLeft: 'a', ArrowRight: 'd' };

const $ = id => document.getElementById(id);
const ui = {
    program: $('program'), run: $('run'), step: $('step'), reset: $('reset'), speed: $('speed'),
    status: $('status'), screen: $('screen'), keys: $('keys'), about: $('about'), flags: $('flags'),
    next: $('next'), page: $('page'), mem: $('mem'), source: $('source'),
    regs: { pc: $('r-pc'), a: $('r-a'), x: $('r-x'), y: $('r-y'), sp: $('r-sp'), cyc: $('r-cyc') },
};

let cpu;            // the WebAssembly module
let memory;         // Uint8Array view of the CPU's $0000-$FFFF
let program;        // the chosen entry of PROGRAMS
let assembled;      // its assembler output
let running = false;

const ctx = ui.screen.getContext('2d');
const pixels = ctx.createImageData(32, 32);

// ------------------------------------------------------------------- setup

function setStatus(text, kind = '') {
    ui.status.textContent = text;
    ui.status.className = `status ${kind}`;
}

function buildFlags() {
    ui.flags.replaceChildren(...FLAGS.map(([label, , meaning]) => {
        const el = document.createElement('span');
        el.className = 'flag';
        el.textContent = label;
        el.title = meaning;
        return el;
    }));
}

// 16 rows of: address, then 16 bytes
const memCells = [];
function buildMemory() {
    const nodes = [];
    for (let row = 0; row < 16; row++) {
        const addr = document.createElement('span');
        addr.className = 'addr';
        nodes.push(addr);
        for (let col = 0; col < 16; col++) {
            const cell = document.createElement('span');
            memCells.push(cell);
            nodes.push(cell);
        }
    }
    ui.mem.replaceChildren(...nodes);
}

// ----------------------------------------------------------------- program

function loadProgram(chosen) {
    pause();
    program = chosen;
    try {
        assembled = assemble(program.source, ORIGIN);
    } catch (err) {
        setStatus(`Assembler error: ${err.message}`, 'error');
        return false;
    }

    memory.fill(0);
    memory.set(assembled.bytes, ORIGIN);
    memory[0xFFFC] = ORIGIN & 0xFF;     // reset vector -> $0600
    memory[0xFFFD] = ORIGIN >> 8;
    cpu._cpu_seed((Math.random() * 0xFFFFFFFF) | 0);
    cpu._cpu_reset();
    cpu._cpu_clear_cycles();

    ui.keys.hidden = !program.keys;
    ui.keys.textContent = program.keys ?? '';
    ui.about.textContent = program.about;
    ui.page.value = program.id === 'fib' ? '0' : ui.page.value;
    renderSource();
    lastPage = -1;
    refresh(true);
    setStatus('Ready');
    return true;
}

function renderSource() {
    const addressOf = new Map(assembled.lines.map(l => [l.line, l.address]));
    ui.source.replaceChildren(...program.source.replace(/\n$/, '').split('\n').map((text, i) => {
        const li = document.createElement('li');
        const a = document.createElement('span');
        a.className = 'a';
        const address = addressOf.get(i + 1);
        a.textContent = address === undefined ? '' : hex(address, 4);
        const code = document.createElement('span');
        const semicolon = text.indexOf(';');
        if (semicolon >= 0) {
            const comment = document.createElement('span');
            comment.className = 'comment';
            comment.textContent = text.slice(semicolon);
            code.append(text.slice(0, semicolon), comment);
        } else {
            code.textContent = text;
        }
        li.append(a, code);
        return li;
    }));
}

// ----------------------------------------------------------------- display

function drawScreen() {
    const data = pixels.data;
    for (let i = 0; i < 1024; i++) {
        const [r, g, b] = PALETTE[memory[SCREEN + i] & 0x0F];
        data[i * 4] = r; data[i * 4 + 1] = g; data[i * 4 + 2] = b; data[i * 4 + 3] = 255;
    }
    ctx.putImageData(pixels, 0, 0);
}

let lastPage = -1;
const lastBytes = new Uint8Array(256);
let currentLine = null;

function refresh(scrollSource) {
    drawScreen();

    const pc = cpu._cpu_pc();
    const status = cpu._cpu_status();
    ui.regs.pc.textContent = hex(pc, 4);
    ui.regs.a.textContent = hex(cpu._cpu_a(), 2);
    ui.regs.x.textContent = hex(cpu._cpu_x(), 2);
    ui.regs.y.textContent = hex(cpu._cpu_y(), 2);
    ui.regs.sp.textContent = hex(cpu._cpu_sp(), 2);
    ui.regs.cyc.textContent = cpu._cpu_cycles().toLocaleString();
    FLAGS.forEach(([, bit], i) => ui.flags.children[i].classList.toggle('on', (status & bit) !== 0));
    ui.next.textContent = `${hex(pc, 4)}  ${disassemble(memory, pc).text}`;

    // memory page: highlight bytes that changed since the last refresh
    const page = Number(ui.page.value);
    const base = page << 8;
    const fresh = page !== lastPage;
    for (let row = 0; row < 16; row++) ui.mem.children[row * 17].textContent = hex(base + row * 16, 4).slice(1);
    for (let i = 0; i < 256; i++) {
        const value = memory[base + i];
        const cell = memCells[i];
        if (fresh || value !== lastBytes[i]) cell.textContent = value.toString(16).toUpperCase().padStart(2, '0');
        cell.className = (value === 0 ? 'zero' : '') + (!fresh && value !== lastBytes[i] ? ' changed' : '') + (base + i === pc ? ' pc' : '');
        lastBytes[i] = value;
    }
    lastPage = page;

    // source: highlight the line about to run
    const line = assembled.lineAt(pc);
    const li = line ? ui.source.children[line - 1] : null;
    if (li !== currentLine) {
        currentLine?.classList.remove('current');
        li?.classList.add('current');
        currentLine = li;
    }
    if (scrollSource && li) li.scrollIntoView({ block: 'nearest' });
}

// ----------------------------------------------------------------- running

function frame() {
    if (!running) return;
    cpu._cpu_run(Number(ui.speed.value));
    if (cpu._cpu_halted()) {
        pause();
        setStatus('Stopped at BRK. Reset to run again.', 'halted');
        refresh(true);
        return;
    }
    refresh(false);
    requestAnimationFrame(frame);
}

function start() {
    if (running) return;
    if (cpu._cpu_halted()) { setStatus('Stopped at BRK. Reset to run again.', 'halted'); return; }
    running = true;
    ui.run.textContent = '❚❚ Pause';
    ui.step.disabled = true;
    setStatus('Running', 'running');
    if (program.keys) ui.screen.focus({ preventScroll: true });
    requestAnimationFrame(frame);
}

function pause() {
    running = false;
    ui.run.textContent = '▶ Run';
    ui.step.disabled = false;
    if (cpu && !cpu._cpu_halted()) setStatus('Paused');
}

function step() {
    if (running) return;
    if (cpu._cpu_halted()) { setStatus('Stopped at BRK. Reset to run again.', 'halted'); return; }
    cpu._cpu_step();
    refresh(true);
    setStatus(cpu._cpu_halted() ? 'Stopped at BRK. Reset to run again.' : 'Paused', cpu._cpu_halted() ? 'halted' : '');
}

function sendKey(e) {
    const key = KEY_ALIASES[e.key] ?? (e.key.length === 1 ? e.key.toLowerCase() : null);
    if (!key) return;
    memory[0xFF] = key.charCodeAt(0);
    e.preventDefault();     // keep arrows and Space from scrolling the page
}

// ------------------------------------------------------------------- start

async function main() {
    buildFlags();
    buildMemory();
    for (const p of PROGRAMS) ui.program.append(new Option(p.name, p.id));

    try {
        cpu = await createCpu6502();
    } catch (err) {
        setStatus(`Couldn't start the CPU: ${err.message}`, 'error');
        return;
    }
    const pointer = cpu._cpu_memory();
    memory = cpu.HEAPU8.subarray(pointer, pointer + 0x10000);

    ui.program.addEventListener('change', () => loadProgram(PROGRAMS.find(p => p.id === ui.program.value)));
    ui.run.addEventListener('click', () => (running ? pause() : start()));
    ui.step.addEventListener('click', step);
    ui.reset.addEventListener('click', () => loadProgram(program));
    ui.page.addEventListener('change', () => refresh(false));
    ui.screen.addEventListener('keydown', sendKey);
    ui.screen.addEventListener('click', () => ui.screen.focus());

    if (loadProgram(PROGRAMS[0])) start();    // something moving on arrival
}

main();
