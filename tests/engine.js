// engine.js - what each port of QuickJS must get right (jsrun: throws if not):
// doubles as IEEE 754 has them, the C library's math, text, closures, promises
function is(a, b, what) { if (!Object.is(a, b)) throw Error(what + ': ' + a + ', not ' + b); }
function near(a, b, what) { if (!(Math.abs(a - b) <= Math.abs(b) * 1e-15)) throw Error(what + ': ' + a + ', not ' + b); }
is(0.1 + 0.2, 0.30000000000000004, 'doubles');
is(4.35 * 100, 434.99999999999994, 'doubles'); is(1 / 3 * 3, 1, 'doubles');
is((0.1 * 3).toString(), '0.30000000000000004', 'to text'); is(1e21 + '', '1e+21', 'to text');
is((1.005).toFixed(2), '1.00', 'toFixed'); is(parseFloat('123.456e-7'), 0.0000123456, 'to number');
is((255).toString(16) + (0.5).toString(2), 'ff0.1', 'radix'); is(5 % -3, 2, '%'); is(-0 % 5, -0, '%');
is(2 ** 53, 9007199254740992, '**'); is(10 ** -5, 0.00001, '**'); is(10 ** 22, 1e22, '**');
near(2 ** 0.5, 1.4142135623730951, '**'); near(1.0000001 ** 1e7, 2.7182816941320818, '**');
is((-8) ** (1 / 3), NaN, '**'); is((-2) ** 3, -8, '**'); is(0 ** -1, Infinity, '**');
near(Math.sin(Math.PI), 1.2246467991473532e-16, 'sin'); near(Math.sin(1e6), -0.34999350217129294, 'sin');
near(Math.cos(1), 0.5403023058681398, 'cos'); near(Math.tan(0.7), 0.8422883804630794, 'tan');
near(Math.exp(700), 1.0142320547350045e304, 'exp'); near(Math.expm1(1e-10), 1.00000000005e-10, 'expm1');
near(Math.log(10), 2.302585092994046, 'log'); near(Math.log1p(-1e-10), -1.00000000005e-10, 'log1p');
near(Math.atan2(-1, -2), -2.677945044588987, 'atan2'); near(Math.acosh(3), 1.762747174039086, 'acosh');
near(Math.cbrt(-27), -3, 'cbrt'); near(Math.hypot(3, 4), 5, 'hypot'); near(Math.tanh(0.25), 0.24491866240370913, 'tanh');
is(Math.round(-0.5), -0, 'round'); is(Math.round(2.5), 3, 'round'); is(Math.round(0.49999999999999994), 0, 'round');
is(Math.trunc(-1.7), -1, 'trunc'); is(Math.floor(-1.2), -2, 'floor'); is(Math.fround(0.1), 0.10000000149011612, 'fround');
is(1e10 | 0, 1410065408, 'to integer'); is(-1 >>> 0, 4294967295, 'to integer'); is(2n ** 100n % 97n, 16n, 'BigInt');
is('Zürich'.toUpperCase(), 'ZÜRICH', 'case'); is('a-b_c'.replace(/[-_](\w)/g, (m, c) => c.toUpperCase()), 'aBC', 'replace');
is('2026-12-26'.match(/(?<y>\d+)-(?<m>\d+)/).groups.m, '12', 'groups'); is([...'a😀b'].length, 3, 'code points');
is(JSON.stringify(JSON.parse('{"a":[1,{"b":null}],"c":"\\u00e9"}')), '{"a":[1,{"b":null}],"c":"é"}', 'JSON');
is([3, 1, 2].toSorted().map(x => x * 2).join(), '2,4,6', 'arrays'); is(new Date(0).toISOString(), '1970-01-01T00:00:00.000Z', 'Date');
class A { #x = 1; get x() { return this.#x; } static #n = 2; static n() { return A.#n; } } is(new A().x + A.n(), 3, 'classes');
function* g() { let i = 0; while (i < 3) yield i++; } is([...g()].join(), '0,1,2', 'generators');
is((({ a: { b = 5 } = {}, ...r }) => b + r.c)({ c: 2 }), 7, 'destructuring'); is(null?.x ?? 'd', 'd', '?. and ??');
let deep = 0; try { (function f() { deep++; f(); })(); } catch (e) { is(e instanceof RangeError, true, 'stack'); } if (deep < 500) throw Error('stack: ' + deep);
let order = ''; Promise.resolve().then(() => { order += 'b'; }); (async () => { order += 'a'; await null; order += 'c'; })();
is(order, 'a', 'promises later'); Promise.resolve().then(() => {}).then(() => { is(order, 'abc', 'promises'); print('engine: ok'); });
