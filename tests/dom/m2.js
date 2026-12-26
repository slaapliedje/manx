import { count } from './m1.js'; // (each needs the other)
globalThis.runs = (globalThis.runs ?? 0) + 1;
export const name = 'm2'; export function up() { return globalThis.runs; } export const where = import.meta.url;
export const cyc = () => count;
