// dom.js - what a page's scripts find in a browser, on js/page.c's functions (M).
// Elements are numbers there; here each has one object while the page lasts.
(function (M, pageURL) {
'use strict';
const G = globalThis, nodes = new Map(), def = Object.defineProperty;
const ELEM = 1, TEXT = 2, ROOT = 3;			// M.type()
const hide = (o, k, v) => def(o, k, { value: v, writable: true, configurable: true });
const str = v => typeof v === 'string' ? v : String(v);
const low = s => str(s).toLowerCase();

function log(...a) {
	M.log(a.map(x => {
		if (typeof x === 'string') return x;
		if (x instanceof Error) return x + '\n' + x.stack;
		if (x instanceof Node) return '<' + x.nodeName + '>';
		try { return typeof x === 'object' && x ? JSON.stringify(x) ?? str(x) : str(x); } catch (e) { return str(x); }
	}).join(' '));
}
function report(e) { log(e); }

// --- events ----------------------------------------------------------------------
class Event {
	constructor(type, o = {}) {
		this.type = str(type); this.bubbles = !!o.bubbles; this.cancelable = !!o.cancelable;
		this.composed = !!o.composed; this.defaultPrevented = false; this.target = this.currentTarget = null;
		this.eventPhase = 0; this.timeStamp = M.now(); this.isTrusted = false;
		hide(this, '_stop', 0);
	}
	preventDefault() { if (this.cancelable) this.defaultPrevented = true; }
	stopPropagation() { this._stop = Math.max(this._stop, 1); }
	stopImmediatePropagation() { this._stop = 2; }
	get returnValue() { return !this.defaultPrevented; }
	set returnValue(v) { if (!v) this.preventDefault(); }
	get cancelBubble() { return this._stop > 0; }
	set cancelBubble(v) { if (v) this.stopPropagation(); }
	get srcElement() { return this.target; }
	composedPath() { return this._path ? [...this._path] : this.target ? path(this.target, this) : []; }
	initEvent(t, b, c) { this.type = t; this.bubbles = !!b; this.cancelable = !!c; }
}
const withFields = (base, list) => class extends base {
	constructor(type, o = {}) { super(type, o); for (const k in list) this[k] = o[k] ?? list[k]; }
	getModifierState() { return false; }
};
const CustomEvent = class CustomEvent extends withFields(Event, { detail: null }) {
	initCustomEvent(t, b, c, d) { this.initEvent(t, b, c); this.detail = d; }
};
const UIEvent = withFields(Event, { detail: 0, view: null });
const keys = { altKey: false, ctrlKey: false, metaKey: false, shiftKey: false };
const MouseEvent = withFields(UIEvent, { ...keys, button: 0, buttons: 0, clientX: 0, clientY: 0, pageX: 0, pageY: 0,
	screenX: 0, screenY: 0, offsetX: 0, offsetY: 0, relatedTarget: null, which: 1 });
const PointerEvent = withFields(MouseEvent, { pointerId: 1, pointerType: 'mouse', isPrimary: true });
const KeyboardEvent = withFields(UIEvent, { ...keys, key: '', code: '', keyCode: 0, which: 0, repeat: false });
const InputEvent = withFields(UIEvent, { data: null, inputType: '' });
const FocusEvent = withFields(UIEvent, { relatedTarget: null });
const WheelEvent = withFields(MouseEvent, { deltaX: 0, deltaY: 0, deltaZ: 0, deltaMode: 0 });
const DragEvent = withFields(MouseEvent, { dataTransfer: null });
const TouchEvent = withFields(UIEvent, { ...keys, touches: [], targetTouches: [], changedTouches: [] });
const CompositionEvent = withFields(UIEvent, { data: '' });
const ClipboardEvent = withFields(Event, { clipboardData: null });
const ErrorEvent = withFields(Event, { message: '', filename: '', lineno: 0, colno: 0, error: null });
const PromiseRejectionEvent = withFields(Event, { promise: null, reason: undefined });
const PopStateEvent = withFields(Event, { state: null });
const HashChangeEvent = withFields(Event, { oldURL: '', newURL: '' });
const StorageEvent = withFields(Event, { key: null, oldValue: null, newValue: null, url: '', storageArea: null });
const BeforeUnloadEvent = withFields(Event, { returnValue: '' });
const PageTransitionEvent = withFields(Event, { persisted: false });
const ProgressEvent = withFields(Event, { lengthComputable: false, loaded: 0, total: 0 });
const CloseEvent = withFields(Event, { wasClean: false, code: 0, reason: '' });
const MessageEvent = withFields(Event, { data: null, origin: '', lastEventId: '', source: null, ports: [] });
const SubmitEvent = withFields(Event, { submitter: null });
const FormDataEvent = withFields(Event, { formData: null });
const ToggleEvent = withFields(Event, { oldState: '', newState: '' });
const SecurityPolicyViolationEvent = withFields(Event, { blockedURI: '', violatedDirective: '', effectiveDirective: '', originalPolicy: '', disposition: 'report' });

const LIST = Symbol('listeners'), ON = Symbol('on');
class EventTarget {
	// (called by its name alone: the window's)
	addEventListener(type, fn, o) {
		if (!this) return G.addEventListener(type, fn, o);
		if (!fn) return;
		type = str(type);
		const capture = typeof o === 'boolean' ? o : !!(o && o.capture);
		const all = this[LIST] || (hide(this, LIST, new Map()), this[LIST]);
		const l = all.get(type) || (all.set(type, []), all.get(type));
		if (l.some(x => x.fn === fn && x.capture === capture)) return;
		const x = { fn, capture, once: !!(o && o.once) };
		l.push(x);
		if (o && o.signal) o.signal.addEventListener('abort', () => this.removeEventListener(type, fn, capture));
		clickable(this, type);
	}
	removeEventListener(type, fn, o) {
		if (!this) return G.removeEventListener(type, fn, o);
		const capture = typeof o === 'boolean' ? o : !!(o && o.capture), all = this[LIST], l = all && all.get(str(type));
		if (!l) return;
		const i = l.findIndex(x => x.fn === fn && x.capture === capture);
		if (i >= 0) all.set(str(type), l.filter((x, k) => k !== i));
		clickable(this, type);
	}
	dispatchEvent(e) {
		if (!this) return G.dispatchEvent(e);
		if (!(e instanceof Event)) throw new TypeError('not an Event');
		fire(this, e);
		return !e.defaultPrevented;
	}
}
const CLICKS = { click: 1, mousedown: 1, mouseup: 1, pointerdown: 1, pointerup: 1 };
function clickable(t, type) {
	if (!CLICKS[type] || !(t instanceof Element)) return;
	const all = t[LIST];
	M.listen(t._id, !!(all && Object.keys(CLICKS).some(k => (all.get(k) || []).length)) || !!handler(t, 'click'));
}
function path(t, e) {
	const p = [t];
	if (t instanceof Node) {
		let n = t;
		for (;;) {
			let q = n.parentNode;
			if (!q && n instanceof ShadowRoot) { if (!e.composed) break; q = n.host; }	// (out of a shadow tree: composed events only)
			if (!q) break;
			p.push(q); n = q;
		}
		if (p[p.length - 1] === document && e.type !== 'load') p.push(G);	// (a file's load isn't the window's)
	}
	return p;
}
const rootOf = n => { while (n.parentNode) n = n.parentNode; return n; };
function under(r, b) {	// is b r, or in it, through shadow roots (the standard's shadow-including inclusive ancestor)
	for (let n = b; n instanceof Node; n = n.parentNode ?? (n instanceof ShadowRoot ? n.host : null)) if (n === r) return true;
	return false;
}
function retarget(a, b) {	// a as seen from b: the host of each shadow tree b isn't in
	for (;;) { const r = rootOf(a); if (!(r instanceof ShadowRoot) || under(r, b)) return a; a = r.host; }
}
// on... : set by a script, or written in the page (compiled when first asked for)
function handler(t, type) {
	const own = t[ON] && t[ON][type];
	if (own !== undefined) return own;
	if (!(t instanceof Element)) return null;
	const src = M.get(t._id, 'on' + type);
	if (src === null) return null;
	let f = null;
	try { f = (0, eval)('(function(event){with(document){with(this){' + src + '\n}}})'); } catch (e) { report(e); }
	setHandler(t, type, f);
	return f;
}
function setHandler(t, type, f) {
	if (!t[ON]) hide(t, ON, {});
	t[ON][type] = typeof f === 'function' ? f : null;
	clickable(t, type);
}
const HANDLERS = ['click', 'change', 'input', 'submit', 'load', 'error', 'focus', 'blur', 'keydown', 'keyup', 'keypress',
	'mouseover', 'mouseout', 'mousedown', 'mouseup', 'mousemove', 'mouseenter', 'mouseleave', 'scroll', 'resize',
	'readystatechange', 'message', 'popstate', 'hashchange', 'beforeunload', 'unload', 'pageshow', 'reset', 'abort',
	'timeout', 'progress', 'loadend', 'touchstart', 'touchend', 'dblclick', 'contextmenu', 'toggle'];
function handlers(proto, list = HANDLERS) {
	for (const k of list) def(proto, 'on' + k, { configurable: true,
		get() { return handler(this, k); }, set(f) { setHandler(this, k, f); } });
}
function run(t, e, phase) {			// phase: 1 going down, 2 there, 3 going up
	e.currentTarget = t; e.eventPhase = phase;
	const l = t[LIST] && t[LIST].get(e.type);
	const on = phase !== 1 ? handler(t, e.type) : null;
	if (on) try {
		if (on.call(t, e) === false && e.type !== 'error') e.preventDefault();
	} catch (x) { report(x); }
	if (l) for (const x of [...l]) {	// (one added now isn't for this event; one taken out isn't, either)
		if (e._stop === 2) return;
		if (!t[LIST].get(e.type).includes(x)) continue;
		if (phase === 1 ? !x.capture : phase === 3 && x.capture) continue;
		if (x.once) t.removeEventListener(e.type, x.fn, x.capture);
		try { typeof x.fn === 'function' ? x.fn.call(t, e) : x.fn.handleEvent(e); } catch (y) { report(y); }
	}
}
function fire(t, e) {
	const p = path(t, e), was = G.event, cross = p.some(n => n instanceof ShadowRoot);
	hide(e, '_path', p);
	e.target = t; G.event = e;
	const at = (n, ph) => { if (cross) e.target = retarget(t, n instanceof Node ? n : document); run(n, e, ph); };
	for (let i = p.length - 1; i > 0 && !e._stop; i--) at(p[i], 1);
	if (!e._stop) at(t, 2);
	if (e.bubbles) for (let i = 1; i < p.length && !e._stop; i++)
		if (p[i] !== G || e.type !== 'load') at(p[i], 3);
	e.currentTarget = null; e.eventPhase = 0; G.event = was;
	if (cross) e.target = retarget(t, document);
	return e.defaultPrevented;
}

// --- the tree ---------------------------------------------------------------------
class DOMException extends Error {
	constructor(m, name = 'Error') { super(m); hide(this, 'name', name); }
}
class NodeList extends Array {
	item(i) { return this[i] ?? null; }
	namedItem(n) { return this.find(e => e.id === n || e.getAttribute('name') === n) ?? null; }
	static get [Symbol.species]() { return Array; }
}
const list = ids => { const l = new NodeList(); for (const i of ids) l.push(node(i)); return l; };
const listOf = a => { const l = new NodeList(); for (const x of a) l.push(x); return l; };

// Elements no script can reach any more give their numbers back (there are 65 000).
// Those in the page are kept by nodes; those in no page are let go by it for a
// moment, each tree's objects holding on to each other: what the engine's collector
// then takes away, nobody had.
let enough = 16000;
function roomy() { if (M.used() >= enough) { sweep(); enough = Math.min(60000, Math.max(16000, M.used() * 1.5 | 0)); } }
function sweep() {
	const l = loosened();
	M.gc();
	const dead = [];
	for (const [id, r] of l) if (!r || !regain(r)) dead.push(id);
	M.forget(dead);
}
function loosened() {
	const trees = new Map();
	for (const id of M.loose()) trees.set(id, null);
	for (const [id, w] of nodes) {
		const top = M.top(id);
		if (!trees.has(top)) continue;
		let t = trees.get(top);
		if (!t) trees.set(top, t = []);
		t.push(w); hide(w, '_all', t);
	}
	const l = [];
	for (const [id, t] of trees) {
		if (t) for (const w of t) nodes.delete(w._id);
		l.push([id, t ? new WeakRef(t) : null]);
	}
	return l;
}
function regain(r) {
	const t = r.deref();
	if (!t) return false;
	for (const w of t) { nodes.set(w._id, w); delete w._all; }
	return true;
}

function node(id) {
	if (!id) return null;
	let n = nodes.get(id);
	if (!n) {
		const t = M.type(id);
		const D = t === ELEM && custom.size ? custom.get(M.name(id)) : undefined;
		const name = t === ELEM ? M.name(id) : '';
		const C = t === TEXT ? Text : t === ROOT ? (id === 1 ? Document : DocumentFragment)
			: name === '#shadow' ? ShadowRoot : CLASSES[name] || HTMLElement;
		n = Object.create(C.prototype);
		hide(n, '_id', id);
		nodes.set(id, n);
		// (a defined custom element is constructed as it is first met, as a browser
		// does for a clone or innerHTML's; a <template>'s content stays inert)
		if (D && !inTemplate(id)) upgrade(n);
	}
	return n;
}
const asNode = x => x instanceof Node ? x : document.createTextNode(str(x));
function putIn(p, x, before) {
	if (!(x instanceof Node)) throw new TypeError('not a Node');
	const b = before ? before._id : 0, add = x instanceof DocumentFragment ? [...x.childNodes] : [x];
	if (before && before.parentNode !== p) throw new DOMException('not a child', 'NotFoundError');
	for (const n of add)
		if (!M.insert(p._id, n._id, b)) throw new DOMException('it would be in itself', 'HierarchyRequestError');
	changed(p, add, []);
	if (M.connected(p._id)) for (const n of add) meet(n);
	if (M.shadowOf(p._id)) for (const n of add) slotChanged(M.slotOf(n._id));
	return x;
}
// a <slot> whose assigned nodes changed says so once, after the script (the
// standard's signal, in the mutation observers' microtask)
const slotPending = new Set();
const slotChanged = id => {
	if (!id || slotPending.has(id)) return;
	slotPending.add(id);
	Promise.resolve().then(() => { slotPending.delete(id); const sl = node(id); if (sl && sl.isConnected) fire(sl, new Event('slotchange', { bubbles: true })); });
};
class Node extends EventTarget {
	get nodeType() { return { 1: 1, 2: 3, 3: this._id === 1 ? 9 : 11 }[M.type(this._id)]; }
	get nodeName() { return this instanceof Element ? this.tagName : this instanceof Text ? '#text'
		: this === document ? '#document' : '#document-fragment'; }
	get nodeValue() { return this instanceof Text ? this.data : null; }
	set nodeValue(v) { if (this instanceof Text) this.data = v ?? ''; }
	get parentNode() { return node(M.parent(this._id)); }
	get parentElement() { const p = this.parentNode; return p instanceof Element ? p : null; }
	get firstChild() { return node(M.first(this._id)); }
	get lastChild() { return node(M.last(this._id)); }
	get nextSibling() { return M.parent(this._id) ? node(M.next(this._id)) : null; }
	get previousSibling() { return node(M.prev(this._id)); }
	get childNodes() { const l = new NodeList(); for (let i = M.first(this._id); i; i = M.next(i)) l.push(node(i)); return l; }
	get ownerDocument() { return this === document ? null : document; }
	get isConnected() { return M.connected(this._id); }
	get baseURI() { return document.baseURI; }
	hasChildNodes() { return M.first(this._id) !== 0; }
	getRootNode(o) { let n = this, p; for (;;) { p = n.parentNode; if (!p && o?.composed && n instanceof ShadowRoot) p = n.host; if (!p) return n; n = p; } }
	appendChild(x) { return putIn(this, x, null); }
	insertBefore(x, b) { return putIn(this, x, b ?? null); }
	removeChild(x) {
		const sl = x instanceof Node && M.shadowOf(this._id) ? M.slotOf(x._id) : 0;
		if (sl) slotChanged(sl);
		if (!x || x.parentNode !== this) throw new DOMException('not a child', 'NotFoundError');
		M.remove(x._id); changed(this, [], [x]); return x;
	}
	replaceChild(x, old) { this.insertBefore(x, old); return this.removeChild(old); }
	contains(x) { return !!x && M.within(this._id, x._id); }
	cloneNode(deep) { roomy(); return node(M.clone(this._id, !!deep)); }
	isSameNode(x) { return x === this; }
	isEqualNode(x) { return !!x && M.html(this._id) === M.html(x._id); }
	compareDocumentPosition(x) {
		if (x === this) return 0;
		if (this.contains(x)) return 20;
		if (x.contains(this)) return 10;
		const a = path(this).reverse(), b = path(x).reverse();
		if (a[0] !== b[0]) return 1;
		let i = 0; while (a[i] === b[i]) i++;
		for (let n = a[i]; n; n = n.nextSibling) if (n === b[i]) return 4;
		return 2;
	}
	normalize() {}
	get textContent() {
		if (this instanceof Text) return this.data;
		let s = '';
		const go = p => { for (let i = M.first(p); i; i = M.next(i)) if (M.type(i) === TEXT) s += M.text(i); else go(i); };
		go(this._id);
		return s;
	}
	set textContent(v) {
		if (this instanceof Text) { this.data = v; return; }
		const was = observers.size ? [...this.childNodes] : [];
		for (let i; (i = M.first(this._id));) M.remove(i);
		v = v == null ? '' : str(v);
		if (v) { roomy(); M.insert(this._id, M.make(null, v)); }
		changed(this, observers.size ? [...this.childNodes] : [], was);
	}
}
for (const [k, v] of Object.entries({ ELEMENT_NODE: 1, ATTRIBUTE_NODE: 2, TEXT_NODE: 3, COMMENT_NODE: 8, DOCUMENT_NODE: 9,
	DOCUMENT_FRAGMENT_NODE: 11, DOCUMENT_POSITION_DISCONNECTED: 1, DOCUMENT_POSITION_PRECEDING: 2,
	DOCUMENT_POSITION_FOLLOWING: 4, DOCUMENT_POSITION_CONTAINS: 8, DOCUMENT_POSITION_CONTAINED_BY: 16 }))
	Node[k] = Node.prototype[k] = v;

class CharacterData extends Node {
	get data() { return M.text(this._id); }
	set data(v) { M.setText(this._id, v == null ? '' : str(v)); changed(this, null, null, 'characterData'); }
	get length() { return this.data.length; }
	get wholeText() { return this.data; }
	appendData(s) { this.data += s; }
	substringData(a, n) { return this.data.substr(a, n); }
	replaceData(a, n, s) { const d = this.data; this.data = d.slice(0, a) + s + d.slice(a + n); }
	insertData(a, s) { this.replaceData(a, 0, s); }
	deleteData(a, n) { this.replaceData(a, n, ''); }
}
class Text extends CharacterData {
	get assignedSlot() { return node(M.slotOf(this._id)); }
	constructor(s = '') { super(); roomy(); hide(this, '_id', M.make(null, str(s))); nodes.set(this._id, this); }
	splitText(a) {
		const d = this.data, t = new Text(d.slice(a));
		this.data = d.slice(0, a);
		if (this.parentNode) this.parentNode.insertBefore(t, this.nextSibling);
		return t;
	}
}
// (comments aren't in Manx's documents: an empty text stands for one)
class Comment extends Text { constructor() { super(''); } get nodeType() { return 8; } get data() { return ''; } set data(v) {} }
class CDATASection extends Text { get nodeType() { return 4; } }
class ProcessingInstruction extends CharacterData { get nodeType() { return 7; } get target() { return ''; } }

// what an element, a document or a fragment can have in it
const Parent = {
	get children() { return listOf(this.childNodes.filter(n => n instanceof Element)); },
	get childElementCount() { return this.children.length; },
	get firstElementChild() { for (let i = M.first(this._id); i; i = M.next(i)) if (M.type(i) === ELEM) return node(i); return null; },
	get lastElementChild() { const c = this.children; return c[c.length - 1] ?? null; },
	append(...a) { for (const x of a) putIn(this, asNode(x), null); },
	prepend(...a) { const f = this.firstChild; for (const x of a) putIn(this, asNode(x), f); },
	replaceChildren(...a) { this.textContent = ''; this.append(...a); },
	querySelector(s) { return select(this, s, true)[0] ?? null; },
	querySelectorAll(s) { return listOf(select(this, s, false)); },
	getElementsByTagName(t) { return list(M.find(this._id, t === '*' ? '*' : 't', low(t))); },
	getElementsByClassName(c) {
		const w = str(c).trim().split(/\s+/);
		return list(M.find(this._id, 'c', w[0]).filter(i => w.every(x => M.hasClass(i, x))));
	},
};
const Child = {
	remove() { const p = this.parentNode; if (p) p.removeChild(this); },
	before(...a) { const p = this.parentNode; if (p) for (const x of a) putIn(p, asNode(x), this); },
	after(...a) { const p = this.parentNode, n = this.nextSibling; if (p) for (const x of a) putIn(p, asNode(x), n); },
	replaceWith(...a) { this.before(...a); this.remove(); },
	get nextElementSibling() { let n = this; while ((n = n.nextSibling)) if (n instanceof Element) return n; return null; },
	get previousElementSibling() { let n = this; while ((n = n.previousSibling)) if (n instanceof Element) return n; return null; },
};
const mix = (C, ...from) => { for (const f of from) for (const k of Reflect.ownKeys(f))
	def(C.prototype, k, { ...Object.getOwnPropertyDescriptor(f, k), enumerable: false }); };
mix(CharacterData, Child);

// --- selectors ----------------------------------------------------------------------
const compiled = new Map(), oddities = [];
function parse(sel) {				// [ [ {comb, tests: [f...], how, what} ... from the right ] ... ]
	let c = compiled.get(sel);
	if (c) return c;
	let i = 0;
	const s = sel, bad = () => { throw new DOMException(`'${sel}' is not a valid selector`, 'SyntaxError'); };
	const space = () => { const a = i; while (/\s/.test(s[i] ?? '')) i++; return i > a; };
	const name = () => {
		let r = '';
		for (;;) {
			const ch = s[i];
			if (ch === '\\') {
				const m = /^[0-9a-f]{1,6}\s?/i.exec(s.slice(i + 1));
				if (m) { r += String.fromCodePoint(parseInt(m[0], 16)); i += 1 + m[0].length; }
				else { r += s[i + 1] ?? ''; i += 2; }
			} else if (ch !== undefined && /[\w\-\u0080-\uffff]/.test(ch)) { r += ch; i++; } else break;
		}
		return r || bad();
	};
	const inside = () => { const a = ++i; for (let d = 1; ; i++) { if (s[i] === undefined) bad();
		if (s[i] === '(') d++; else if (s[i] === ')' && !--d) return s.slice(a, i++); } };
	const nth = a => {
		a = a.trim().toLowerCase();
		if (a === 'odd') return [2, 1];
		if (a === 'even') return [2, 0];
		const m = /^([+-]?\d*)n\s*(?:([+-])\s*(\d+))?$/.exec(a);
		if (m) return [m[1] === '' || m[1] === '+' ? 1 : m[1] === '-' ? -1 : +m[1], m[3] ? +(m[2] + m[3]) : 0];
		return isNaN(+a) ? bad() : [0, +a];
	};
	const isNth = (n, [a, b]) => a === 0 ? n === b : (n - b) / a >= 0 && (n - b) % a === 0;
	const place = (e, type, end) => {	// (counted from 1 among its like)
		const p = e.parentNode; if (!p) return 1;
		let l = p.children; if (type) l = l.filter(x => x.localName === e.localName);
		return end ? l.length - l.indexOf(e) : l.indexOf(e) + 1;
	};
	const pseudo = n => {
		const arg = s[i] === '(' ? inside() : null;
		switch (n) {
		case 'not': { const l = parse(arg.trim()); return e => !l.some(x => matches(e, x)); }
		case 'is': case 'where': case 'matches': case '-webkit-any': { const l = parse(arg.trim()); return e => l.some(x => matches(e, x)); }
		case 'has': { const l = arg.trim(); return e => select(e, /^[>+~]/.test(l) ? ':scope ' + l : l, true).length > 0; }
		case 'first-child': return e => !e.previousElementSibling;
		case 'last-child': return e => !e.nextElementSibling;
		case 'only-child': return e => !e.previousElementSibling && !e.nextElementSibling;
		case 'first-of-type': return e => place(e, true) === 1;
		case 'last-of-type': return e => place(e, true, true) === 1;
		case 'only-of-type': return e => place(e, true) === 1 && place(e, true, true) === 1;
		case 'nth-child': { const x = nth(arg); return e => isNth(place(e), x); }
		case 'nth-last-child': { const x = nth(arg); return e => isNth(place(e, false, true), x); }
		case 'nth-of-type': { const x = nth(arg); return e => isNth(place(e, true), x); }
		case 'nth-last-of-type': { const x = nth(arg); return e => isNth(place(e, true, true), x); }
		case 'empty': return e => !e.childNodes.some(x => x instanceof Element || x.data);
		case 'root': return e => e === document.documentElement;
		case 'scope': return (e, r) => e === (r === document ? document.documentElement : r);
		case 'checked': return e => !!e.checked || (e.localName === 'option' && e.selected);
		case 'disabled': return e => /^(button|input|select|textarea|option|optgroup|fieldset)$/.test(e.localName) && e.hasAttribute('disabled');
		case 'enabled': return e => 'disabled' in e && !e.hasAttribute('disabled');
		case 'link': case 'any-link': return e => e.localName === 'a' && e.hasAttribute('href');
		case 'focus': case 'focus-visible': return e => document.activeElement === e;
		case 'focus-within': return e => e.contains(document.activeElement);
		case 'defined': return e => !e.localName.includes('-') || custom.has(e.localName);
		case 'hover': case 'active': case 'visited': case 'target': case 'indeterminate': case 'autofill': case '-webkit-autofill': return () => false;
		default: return bad();
		}
	};
	const compound = () => {
		const x = { tests: [], how: '*', what: '', comb: '', w: [] };	// (w: the same for M.sel)
		const odd = [], say = (...a) => { x.w.push(...a); };	// (odd: tests only done here, after the others)
		const a = i;
		for (;;) {
			const ch = s[i];
			if (ch === '*') i++;
			else if (ch === '.') { i++; const n = name(); x.tests.push(e => M.hasClass(e._id, n)); say('.', n, ''); if (x.how !== 'i') { x.how = 'c'; x.what = n; } }
			else if (ch === '#') { i++; const n = name(); x.tests.push(e => M.get(e._id, 'id') === n); say('=', 'id', n); x.how = 'i'; x.what = n; }
			else if (ch === '[') {
				i++; space(); const n = low(name()); space();
				const m = /^([~|^$*]?=)\s*(?:"((?:[^"\\]|\\.)*)"|'((?:[^'\\]|\\.)*)'|([^\s\]]+))\s*([is])?\s*\]/i.exec(s.slice(i));
				if (m) {
					i += m[0].length;
					const ci = low(m[5] ?? '') === 'i', f = z => ci ? z.toLowerCase() : z;
					const v = f((m[2] ?? m[3] ?? m[4]).replace(/\\(.)/g, '$1'));
					const ok = { '=': z => z === v, '~=': z => v !== '' && z.split(/\s+/).includes(v), '|=': z => z === v || z.startsWith(v + '-'),
						'^=': z => v !== '' && z.startsWith(v), '$=': z => v !== '' && z.endsWith(v), '*=': z => v !== '' && z.includes(v) }[m[1]];
					x.tests.push(e => { const z = M.get(e._id, n); return z !== null && ok(f(z)); });
					if (ci) odd.push(x.tests.at(-1)); else say(m[1] === '=' ? '=' : m[1][0], n, v);
				} else if (s[i] === ']') { i++; x.tests.push(e => M.get(e._id, n) !== null); say('[', n, ''); } else bad();
			} else if (ch === ':') { i++; if (s[i] === ':') bad(); const n = low(name()), at = i; x.tests.push(pseudo(n));
				const sub = /^(not|is|where|matches|-webkit-any)$/.test(n) ? handle(s.slice(at + 1, i - 1).trim()) : -1, plain = { 'first-child': 'F', 'last-child': 'L', root: 'R', scope: 'S', disabled: 'D' }[n];
				if (sub >= 0) say(n === 'not' ? 'N' : 'I', String(sub), ''); else if (plain) say(plain, '', ''); else odd.push(x.tests.at(-1)); }
			else if (i === a && ch !== undefined && /[\w\\\u0080-\uffff-]/.test(ch)) {
				const n = low(name()); x.tests.push(e => M.name(e._id) === n); say('t', n, ''); x.how = 't'; x.what = n;
			} else break;
		}
		if (i === a) bad();
		for (const f of odd) say('J', String(oddities.push(f) - 1), '');
		return x;
	};
	c = [];
	for (;;) {
		const one = [];
		space();
		for (let comb = ''; ; ) {
			const x = compound(); x.comb = comb; one.unshift(x);
			const sp = space();
			if (s[i] === undefined || s[i] === ',') break;
			if (/[>+~]/.test(s[i])) { comb = s[i++]; space(); } else if (sp) comb = ' '; else bad();
		}
		c.push(one);
		if (s[i] === undefined) break;
		i++;
	}
	if (compiled.size > 400) compiled.clear();
	compiled.set(sel, c);
	return c;
}
// the same in C, by its number; -1: only here
const handles = new Map();
function handle(sel) {
	let h = handles.get(sel);
	if (h !== undefined) return h;
	const c = parse(sel);
	const w = [];
	for (const one of c) { for (const x of one) w.push('{', x.comb, '', ...x.w); w.push(',', '', ''); }
	h = M.sel(w);
	handles.set(sel, h);
	return h;
}
function matches(e, one, root, k = 0) {
	for (const t of one[k].tests) if (!t(e, root)) return false;
	if (k + 1 === one.length) return true;
	switch (one[k].comb) {
	case ' ': for (let p = e.parentElement; p; p = p.parentElement) if (matches(p, one, root, k + 1)) return true; return false;
	case '>': { const p = e.parentElement; return !!p && matches(p, one, root, k + 1); }
	case '+': { const p = e.previousElementSibling; return !!p && matches(p, one, root, k + 1); }
	default: for (let p = e.previousElementSibling; p; p = p.previousElementSibling) if (matches(p, one, root, k + 1)) return true; return false;
	}
}
function select(root, sel, first) {
	const h = handle(sel = str(sel).trim());
	if (h >= 0) return M.query(h, root._id, first).map(node);
	const c = parse(sel);
	if (c.length === 1) {
		const one = c[0], out = [];
		for (const id of M.find(root._id, one[0].how, one[0].what)) {
			const e = node(id);
			if (matches(e, one, root)) { out.push(e); if (first) break; }
		}
		return out;
	}
	const out = [];
	for (const id of M.find(root._id, '*')) {
		const e = node(id);
		if (c.some(one => matches(e, one, root))) { out.push(e); if (first) break; }
	}
	return out;
}

// --- elements ------------------------------------------------------------------------
class DOMTokenList {
	constructor(e, a) { hide(this, '_e', e); hide(this, '_a', a); }
	_get() { return (this._e.getAttribute(this._a) ?? '').split(/\s+/).filter(Boolean); }
	_set(l) { const v = l.join(' '); if (v !== this._e.getAttribute(this._a)) this._e.setAttribute(this._a, v); }
	get length() { return this._get().length; }
	get value() { return this._e.getAttribute(this._a) ?? ''; }
	set value(v) { this._e.setAttribute(this._a, v); }
	item(i) { return this._get()[i] ?? null; }
	contains(c) { return this._get().includes(str(c)); }
	add(...c) { this._set([...new Set([...this._get(), ...c.map(str)])]); }
	remove(...c) { c = c.map(str); const l = this._get(); if (l.some(x => c.includes(x))) this._set(l.filter(x => !c.includes(x))); }
	toggle(c, on) { on = on === undefined ? !this.contains(c) : !!on; on ? this.add(c) : this.remove(c); return on; }
	replace(a, b) { const l = this._get(), i = l.indexOf(a); if (i < 0) return false; l[i] = b; this._set([...new Set(l)]); return true; }
	supports() { return true; }
	forEach(f, t) { this._get().forEach((x, i) => f.call(t, x, i, this)); }
	keys() { return this._get().keys(); }
	values() { return this._get().values(); }
	entries() { return this._get().entries(); }
	[Symbol.iterator]() { return this._get()[Symbol.iterator](); }
	toString() { return this.value; }
}
const dash = k => k === 'cssFloat' ? 'float' : k.replace(/[A-Z]/g, c => '-' + c.toLowerCase()).replace(/^(webkit|moz|ms)-/, '-$1-');
const prop = k => (k = str(k)).startsWith('--') ? k : low(k);
class CSSStyleDeclaration {
	constructor(e) { hide(this, '_e', e); }
	_all() {
		const m = new Map();
		for (const d of (this._e ? this._e.getAttribute('style') ?? '' : '').match(/(?:[^;("']|\([^)]*\)|"[^"]*"|'[^']*')+/g) ?? []) {
			const i = d.indexOf(':');
			if (i > 0) { const k = d.slice(0, i).trim(); m.set(k.startsWith('--') ? k : k.toLowerCase(), d.slice(i + 1).trim()); }
		}
		return m;
	}
	getPropertyValue(k) { return ((this._e && M.style(this._e._id, prop(k))) ?? '').replace(/\s*!important$/, ''); }
	getPropertyPriority(k) { return /!important$/.test((this._e && M.style(this._e._id, prop(k))) ?? '') ? 'important' : ''; }
	setProperty(k, v, p) {
		k = prop(k); v = v == null ? '' : str(v).trim();
		const e = this._e, old = custom.size || observers.size ? M.get(e._id, 'style') : null;
		if (M.style(e._id, k, v === '' ? null : v + (p ? ' !important' : '')) && (custom.size || observers.size)) attrChanged(e, 'style', old, M.get(e._id, 'style'));
	}
	removeProperty(k) { const v = this.getPropertyValue(k); this.setProperty(k, ''); return v; }
	get cssText() { return this._e.getAttribute('style') ?? ''; }
	set cssText(v) { if (v) this._e.setAttribute('style', v); else this._e.removeAttribute('style'); }
	get length() { return this._all().size; }
	item(i) { return [...this._all().keys()][i] ?? ''; }
}
const styleOf = e => new Proxy(new CSSStyleDeclaration(e), {
	get(t, k) { return k in t || typeof k === 'symbol' ? (typeof t[k] === 'function' ? t[k].bind(t) : t[k]) : /^\d+$/.test(k) ? t.item(+k) : t.getPropertyValue(dash(k)); },
	set(t, k, v) { if (k in t) t[k] = v; else t.setProperty(dash(k), v); return true; },
	has: (t, k) => k in t || typeof k === 'string',
});
class Attr { constructor(e, n) { this.ownerElement = e; this.name = this.localName = this.nodeName = n; }
	get value() { return this.ownerElement.getAttribute(this.name) ?? ''; } set value(v) { this.ownerElement.setAttribute(this.name, v); }
	get nodeValue() { return this.value; } get specified() { return true; } }
class DOMRect { constructor(x = 0, y = 0, w = 0, h = 0) { Object.assign(this, { x, y, width: w, height: h, left: x, top: y, right: x + w, bottom: y + h }); }
	toJSON() { return { ...this }; } }

class Element extends Node {
	constructor() {
		super();
		const n = names.get(new.target);
		if (!n) throw new TypeError('Illegal constructor');
		if (upgrading) { const e = upgrading; upgrading = null; return e; }	// (the constructor's `this' is the element there is)
		roomy(); hide(this, '_id', M.make(n)); nodes.set(this._id, this);
	}
	get localName() { return M.name(this._id); }
	get tagName() { return M.name(this._id).toUpperCase(); }
	get namespaceURI() { return this.localName === 'svg' ? 'http://www.w3.org/2000/svg' : 'http://www.w3.org/1999/xhtml'; }
	get prefix() { return null; }
	getAttribute(n) { return M.get(this._id, low(n)); }
	getAttributeNS(x, n) { return this.getAttribute(n); }
	hasAttribute(n) { return M.get(this._id, low(n)) !== null; }
	setAttribute(n, v) {
		n = low(n); v = str(v);
		const old = custom.size || observers.size ? M.get(this._id, n) : null;
		M.set(this._id, n, v);
		if (n.startsWith('on')) { if (this[ON]) delete this[ON][n.slice(2)]; clickable(this, n.slice(2)); }
		attrChanged(this, n, old, v);
	}
	setAttributeNS(x, n, v) { this.setAttribute(n.replace(/^.*:/, ''), v); }
	removeAttribute(n) {
		n = low(n);
		const old = M.get(this._id, n);
		if (old === null) return;
		M.set(this._id, n, null);
		if (n.startsWith('on')) { if (this[ON]) delete this[ON][n.slice(2)]; clickable(this, n.slice(2)); }
		attrChanged(this, n, old, null);
	}
	removeAttributeNS(x, n) { this.removeAttribute(n); }
	toggleAttribute(n, on) { on = on === undefined ? !this.hasAttribute(n) : !!on; if (on) { if (!this.hasAttribute(n)) this.setAttribute(n, ''); } else this.removeAttribute(n); return on; }
	getAttributeNames() { return M.names(this._id); }
	hasAttributes() { return M.names(this._id).length > 0; }
	getAttributeNode(n) { return this.hasAttribute(n) ? new Attr(this, low(n)) : null; }
	get attributes() {
		const l = new NodeList(); for (const n of M.names(this._id)) { const a = new Attr(this, n); l.push(a); if (!(n in l)) hide(l, n, a); }
		hide(l, 'getNamedItem', n => this.getAttributeNode(n)); hide(l, 'removeNamedItem', n => this.removeAttribute(n)); hide(l, 'setNamedItem', x => this.setAttribute(x.name, x.value)); return l;
	}
	get id() { return this.getAttribute('id') ?? ''; }
	set id(v) { this.setAttribute('id', v); }
	get className() { return this.getAttribute('class') ?? ''; }
	set className(v) { this.setAttribute('class', v); }
	get classList() { return this._cl || (hide(this, '_cl', new DOMTokenList(this, 'class')), this._cl); }
	set classList(v) { this.className = v; }
	get style() { return this._st || (hide(this, '_st', styleOf(this)), this._st); }
	set style(v) { this.style.cssText = v; }
	get dataset() {
		const e = this, at = k => 'data-' + str(k).replace(/[A-Z]/g, c => '-' + c.toLowerCase());
		return new Proxy({}, {
			get: (t, k) => typeof k === 'symbol' ? undefined : e.getAttribute(at(k)) ?? undefined,
			set(t, k, v) { e.setAttribute(at(k), v); return true; },
			has: (t, k) => typeof k === 'string' && e.hasAttribute(at(k)),
			deleteProperty(t, k) { e.removeAttribute(at(k)); return true; },
			ownKeys: () => e.getAttributeNames().filter(n => n.startsWith('data-')).map(n => n.slice(5).replace(/-([a-z])/g, (m, c) => c.toUpperCase())),
			getOwnPropertyDescriptor: (t, k) => typeof k === 'string' && e.hasAttribute(at(k)) ? { value: e.getAttribute(at(k)), writable: true, enumerable: true, configurable: true } : undefined,
		});
	}
	get innerHTML() { return M.html(this._id, true); }
	set innerHTML(h) {
		const was = observers.size ? [...this.childNodes] : [], to = this.localName === 'template' ? this.content : this;
		for (let i; (i = M.first(to._id));) M.remove(i);
		roomy();
		M.parse(to._id, h == null ? '' : str(h), this.localName);
		markRun(to._id);
		changed(this, observers.size ? [...this.childNodes] : [], was);
		if (this.isConnected) for (const n of this.childNodes) meet(n);
	}
	get outerHTML() { return M.html(this._id); }
	set outerHTML(h) { const p = this.parentNode; if (p) { p.insertBefore(fragment(h, p.localName), this); this.remove(); } }
	insertAdjacentHTML(w, h) { this._at(w, fragment(h, /^(before|after)(begin|end)$/i.test(w) && !/^before$|^after$/i.test(w) ? this.localName : this.localName)); }
	insertAdjacentElement(w, e) { this._at(w, e); return e; }
	insertAdjacentText(w, s) { this._at(w, new Text(s)); }
	_at(w, x) {
		switch (low(w)) {
		case 'beforebegin': if (this.parentNode) this.parentNode.insertBefore(x, this); break;
		case 'afterbegin': this.insertBefore(x, this.firstChild); break;
		case 'beforeend': this.appendChild(x); break;
		case 'afterend': if (this.parentNode) this.parentNode.insertBefore(x, this.nextSibling); break;
		default: throw new DOMException('where?', 'SyntaxError');
		}
	}
	matches(s) { const h = handle(s = str(s).trim()); return h >= 0 ? M.is(h, this._id, this._id) : parse(s).some(one => matches(this, one, this)); }
	webkitMatchesSelector(s) { return this.matches(s); }
	closest(s) {
		const h = handle(s = str(s).trim());
		if (h >= 0) return node(M.closest(h, this._id));
		const c = parse(s); for (let e = this; e; e = e.parentElement) if (c.some(one => matches(e, one, this))) return e; return null;
	}
	getBoundingClientRect() { const b = M.box(this._id); return b ? new DOMRect(...b) : new DOMRect(); }
	getClientRects() { const r = this.getBoundingClientRect(); return r.width || r.height ? [r] : []; }
	scrollIntoView() { const b = M.box(this._id); if (b) M.scroll(b[1] + M.window()[2]); }
	get clientWidth() { return this === document.documentElement || this === document.body ? M.window()[0] : this.getBoundingClientRect().width; }
	get clientHeight() { return this === document.documentElement || this === document.body ? M.window()[1] : this.getBoundingClientRect().height; }
	get clientLeft() { return 0; }
	get clientTop() { return 0; }
	get scrollWidth() { return this.clientWidth; }
	get scrollHeight() { return this.clientHeight; }
	get scrollLeft() { return 0; }
	set scrollLeft(v) {}
	get scrollTop() { return this === document.documentElement || this === document.body ? M.window()[2] : 0; }
	set scrollTop(v) { if (this === document.documentElement || this === document.body) M.scroll(v); }
	scrollTo() {} scrollBy() {} scroll() {}
	// A shadow root: a tree of its own under the element (C keeps it as a child no
	// script sees as one, doc.h), shown in place of the element's children, which
	// its <slot>s show. Its mode is kept as an attribute of it.
	attachShadow(o = {}) {
		if (M.shadowOf(this._id)) throw new DOMException('it has one', 'NotSupportedError');
		const r = M.shadow(this._id);
		if (!r) throw new DOMException('no shadow root for this', 'NotSupportedError');
		M.set(r, 'shadowrootmode', o.mode === 'closed' ? 'closed' : 'open');
		return node(r);
	}
	get shadowRoot() { const r = M.shadowOf(this._id); return r && M.get(r, 'shadowrootmode') !== 'closed' ? node(r) : null; }
	get assignedSlot() { return node(M.slotOf(this._id)); }
	attachInternals() {
		const e = this;
		return { get shadowRoot() { return e.shadowRoot; }, setFormValue() {}, setValidity() {}, checkValidity: () => true, reportValidity: () => true,
			get validity() { return { valid: true, valueMissing: false, customError: false }; }, get validationMessage() { return ''; }, get willValidate() { return false; },
			get form() { return e.closest('form'); }, get labels() { return []; }, states: new Set() };
	}
	animate() { return { finished: Promise.resolve(), cancel() {}, finish() {}, play() {}, pause() {}, addEventListener() {} }; }
	getAnimations() { return []; }
	setPointerCapture() {} releasePointerCapture() {}
}
mix(Element, Parent, Child);
handlers(Element.prototype);
for (const a of ['title', 'lang', 'dir', 'role', 'slot', 'accessKey', 'nonce']) reflect(Element, a);
for (const a of ['Label', 'Hidden', 'Expanded', 'Controls', 'Current', 'Selected', 'Checked', 'Disabled', 'Live', 'Pressed'])
	def(Element.prototype, 'aria' + a, { configurable: true, get() { return this.getAttribute('aria-' + low(a)); }, set(v) { this.setAttribute('aria-' + low(a), v); } });

// an attribute as a property: text, yes or no, a number, a URL
function reflect(C, name, kind = 's', attr = low(name)) {
	def(C.prototype, name, { configurable: true, enumerable: true,
		get() { const v = this.getAttribute(attr); return kind === 'b' ? v !== null : kind === 'n' ? parseInt(v ?? '0', 10) || 0
			: kind === 'u' ? v === null ? '' : absolute(v) : v ?? ''; },
		set(v) { if (kind === 'b') this.toggleAttribute(attr, !!v); else this.setAttribute(attr, v); } });
}
class HTMLElement extends Element {
	click() { act(this); }
	focus() { if (document._active !== this) { const was = document._active; document._active = this; if (was) fire(was, new FocusEvent('blur')); M.focus(this._id); fire(this, new FocusEvent('focus')); fire(this, new FocusEvent('focusin', { bubbles: true })); } }
	blur() { if (document._active === this) { document._active = null; fire(this, new FocusEvent('blur')); fire(this, new FocusEvent('focusout', { bubbles: true })); } }
	get innerText() { return this.textContent.replace(/[ \t\n]+/g, ' ').trim(); }
	set innerText(v) { this.textContent = v; }
	get outerText() { return this.innerText; }
	get offsetWidth() { return this.getBoundingClientRect().width; }
	get offsetHeight() { return this.getBoundingClientRect().height; }
	get offsetLeft() { return this.getBoundingClientRect().left; }
	get offsetTop() { return this.getBoundingClientRect().top + M.window()[2]; }
	get offsetParent() { return this.isConnected && M.box(this._id) ? document.body : null; }
	get isContentEditable() { return false; }
	get tabIndex() { const v = this.getAttribute('tabindex'); return v === null ? /^(a|button|input|select|textarea)$/.test(this.localName) ? 0 : -1 : +v; }
	set tabIndex(v) { this.setAttribute('tabindex', v); }
	showPopover() {} hidePopover() {} togglePopover() {}
}
reflect(HTMLElement, 'hidden', 'b'); reflect(HTMLElement, 'draggable', 'b'); reflect(HTMLElement, 'inert', 'b');

// fields: what is in them is the browser's to know, once they are in the page
class Field extends HTMLElement {
	get form() { return this.closest('form'); }
	get labels() { return listOf([...document.getElementsByTagName('label')].filter(l => l.control === this)); }
	get value() { return M.field(this._id, 'v') ?? this._v ?? this.getAttribute('value') ?? ''; }
	set value(v) { v = v == null ? '' : str(v); if (M.field(this._id, 'v') === null) { hide(this, '_v', v); waiting.add(this); } else M.field(this._id, 'v', v); }
	get defaultValue() { return this.getAttribute('value') ?? ''; }
	set defaultValue(v) { this.setAttribute('value', v); }
	get willValidate() { return true; }
	get validity() { const missing = this.hasAttribute('required') && !this.value; return { valid: !missing, valueMissing: missing }; }
	get validationMessage() { return ''; }
	checkValidity() { return this.validity.valid; }
	reportValidity() { return this.validity.valid; }
	setCustomValidity() {} select() { this.focus(); } setSelectionRange() {}
	get selectionStart() { return this.value.length; } get selectionEnd() { return this.value.length; }
	set selectionStart(v) {} set selectionEnd(v) {}
}
for (const a of ['name', 'placeholder', 'pattern', 'autocomplete', 'min', 'max', 'step']) reflect(Field, a);
for (const a of ['disabled', 'required', 'readOnly', 'autofocus', 'multiple']) reflect(Field, a, 'b');
const waiting = new Set();			// values given to fields the browser hasn't met
class HTMLInputElement extends Field {
	get type() { return low(this.getAttribute('type') ?? 'text'); }
	set type(v) { this.setAttribute('type', v); }
	get checked() { const v = M.field(this._id, 'c'); return v === null ? this._c ?? this.hasAttribute('checked') : v !== ''; }
	set checked(v) { if (M.field(this._id, 'c') === null) { hide(this, '_c', !!v); waiting.add(this); } else M.field(this._id, 'c', v ? '1' : ''); }
	get value() { return /^(checkbox|radio)$/.test(this.type) ? this.getAttribute('value') ?? 'on' : super.value; }
	set value(v) { if (/^(checkbox|radio|submit|button|hidden|reset)$/.test(this.type)) this.setAttribute('value', v); if (!/^(checkbox|radio)$/.test(this.type)) super.value = v; }
	get valueAsNumber() { return parseFloat(this.value); }
	get files() { return []; }
}
reflect(HTMLInputElement, 'defaultChecked', 'b', 'checked'); reflect(HTMLInputElement, 'src', 'u'); reflect(HTMLInputElement, 'alt');
class HTMLTextAreaElement extends Field {
	get type() { return 'textarea'; }
	get value() { return M.field(this._id, 'v') ?? this._v ?? this.textContent; }
	set value(v) { super.value = v; }
}
class HTMLButtonElement extends Field { get type() { const t = low(this.getAttribute('type') ?? ''); return t === 'button' || t === 'reset' ? t : 'submit'; } set type(v) { this.setAttribute('type', v); }
	get value() { return this.getAttribute('value') ?? ''; } set value(v) { this.setAttribute('value', v); } }
class HTMLSelectElement extends Field {
	get type() { return this.multiple ? 'select-multiple' : 'select-one'; }
	get options() { return this.getElementsByTagName('option'); }
	get length() { return this.options.length; }
	get selectedIndex() { const o = this.options, v = M.field(this._id, 'c'); if (v !== null && v !== '') return o.findIndex(x => x._id === +v);
		const i = o.findIndex(x => x.hasAttribute('selected')); return this._c ?? (i < 0 && o.length ? 0 : i); }
	set selectedIndex(i) { const o = this.options[i]; if (M.field(this._id, 'c') === null) { hide(this, '_c', i); waiting.add(this); } else if (o) M.field(this._id, 'c', o._id); }
	get selectedOptions() { const o = this.options[this.selectedIndex]; return listOf(o ? [o] : []); }
	get value() { const o = this.options[this.selectedIndex]; return o ? o.value : ''; }
	set value(v) { const i = this.options.findIndex(o => o.value === str(v)); if (i >= 0) this.selectedIndex = i; }
	add(o, b) { this.insertBefore(o, b ?? null); }
	item(i) { return this.options[i] ?? null; }
}
class HTMLOptionElement extends HTMLElement {
	get value() { return this.getAttribute('value') ?? this.text; } set value(v) { this.setAttribute('value', v); }
	get text() { return this.innerText; } set text(v) { this.textContent = v; }
	get label() { return this.getAttribute('label') ?? this.text; }
	get index() { const s = this.closest('select'); return s ? s.options.indexOf(this) : 0; }
	get selected() { const s = this.closest('select'); return s ? s.selectedOptions.includes(this) : this.hasAttribute('selected'); }
	set selected(v) { const s = this.closest('select'); if (s) { if (v) s.selectedIndex = this.index; } else this.toggleAttribute('selected', !!v); }
}
reflect(HTMLOptionElement, 'disabled', 'b'); reflect(HTMLOptionElement, 'defaultSelected', 'b', 'selected');
class HTMLFormElement extends HTMLElement {
	get elements() { const l = listOf(select(this, 'input,select,textarea,button', false)); for (const e of l) for (const k of [e.name, e.id]) if (k && !(k in l)) hide(l, k, e); return l; }
	get length() { return this.elements.length; }
	submit() { M.submit(this._id); }
	requestSubmit() { if (!fire(this, new Event('submit', { bubbles: true, cancelable: true }))) M.submit(this._id); }
	reset() { fire(this, new Event('reset', { bubbles: true })); for (const e of this.elements) { if ('checked' in e) e.checked = e.defaultChecked; else if (e.localName !== 'button' && e.localName !== 'select') e.value = e.defaultValue; } }
	checkValidity() { return this.elements.every(e => e.checkValidity()); }
	reportValidity() { return this.checkValidity(); }
	get method() { return low(this.getAttribute('method') ?? 'get'); } set method(v) { this.setAttribute('method', v); }
}
// (form.q: its field of that name; several: a list, whose value is the ticked one's)
function named(f, k) {
	const l = select(f, 'input,select,textarea,button', false).filter(e => M.get(e._id, 'name') === k || M.get(e._id, 'id') === k);
	if (l.length < 2) return l[0];
	const r = listOf(l);
	def(r, 'value', { get: () => l.find(e => e.checked)?.value ?? '', set(v) { for (const e of l) if (e.value === str(v)) e.checked = true; } });
	return r;
}
Object.setPrototypeOf(HTMLFormElement.prototype, new Proxy(HTMLElement.prototype, {
	get: (t, k, r) => k in t || typeof k !== 'string' || !r._id ? Reflect.get(t, k, r) : named(r, k), getPrototypeOf: () => HTMLElement.prototype }));
reflect(HTMLFormElement, 'action', 'u'); reflect(HTMLFormElement, 'name'); reflect(HTMLFormElement, 'target'); reflect(HTMLFormElement, 'enctype');
class HTMLLabelElement extends HTMLElement { get control() { const f = this.getAttribute('for'); return f ? document.getElementById(f) : this.querySelector('input,select,textarea,button'); } }
reflect(HTMLLabelElement, 'htmlFor', 's', 'for');
class HTMLAnchorElement extends HTMLElement { toString() { return this.href; } get text() { return this.textContent; } }
reflect(HTMLAnchorElement, 'href', 'u'); for (const a of ['target', 'rel', 'download', 'type', 'hreflang']) reflect(HTMLAnchorElement, a);
for (const k of ['protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash', 'origin'])
	def(HTMLAnchorElement.prototype, k, { configurable: true, get() { try { return new URL(this.href)[k]; } catch (e) { return ''; } },
		set(v) { const u = new URL(this.href); u[k] = v; this.href = u.href; } });
class HTMLImageElement extends HTMLElement {
	get complete() { return true; } get naturalWidth() { return this.offsetWidth; } get naturalHeight() { return this.offsetHeight; }
	decode() { return Promise.resolve(); } get currentSrc() { return this.src; }
}
reflect(HTMLImageElement, 'src', 'u'); for (const a of ['alt', 'srcset', 'sizes', 'loading', 'decoding', 'crossOrigin', 'useMap']) reflect(HTMLImageElement, a);
reflect(HTMLImageElement, 'width', 'n'); reflect(HTMLImageElement, 'height', 'n');
class HTMLScriptElement extends HTMLElement { get text() { return this.textContent; } set text(v) { this.textContent = v; } }
reflect(HTMLScriptElement, 'src', 'u'); for (const a of ['type', 'charset', 'integrity', 'crossOrigin', 'event']) reflect(HTMLScriptElement, a);
for (const a of ['async', 'defer', 'noModule']) reflect(HTMLScriptElement, a, 'b');
HTMLScriptElement.supports = t => t === 'classic' || t === 'module' || t === 'importmap';
class HTMLLinkElement extends HTMLElement { get relList() { return new DOMTokenList(this, 'rel'); } get sheet() { return null; } }
reflect(HTMLLinkElement, 'href', 'u'); for (const a of ['rel', 'type', 'media', 'as']) reflect(HTMLLinkElement, a); reflect(HTMLLinkElement, 'disabled', 'b');
class HTMLStyleElement extends HTMLElement { get sheet() { const e = this; return { cssRules: [], insertRule(r) { e.append(r + '\n'); return 0; }, deleteRule() {} }; } }
class HTMLTemplateElement extends HTMLElement {
	get content() { if (!this._f) { hide(this, '_f', new DocumentFragment()); tplRoots.add(this._f._id); while (this.firstChild) this._f.appendChild(this.firstChild); } return this._f; }
}
class HTMLSlotElement extends HTMLElement {
	assignedNodes(o) { const l = M.assigned(this._id).map(node); return l.length || !o?.flatten ? l : Array.from(this.childNodes); }
	assignedElements(o) { return this.assignedNodes(o).filter(n => n instanceof Element); }
	assign() {}
}
reflect(HTMLSlotElement, 'name');
class HTMLDialogElement extends HTMLElement { show() { this.open = true; } showModal() { this.open = true; } close(v) { this.open = false; this.returnValue = v; fire(this, new Event('close')); } }
reflect(HTMLDialogElement, 'open', 'b');
class HTMLMediaElement extends HTMLElement { play() { return Promise.reject(new DOMException('no sound or video', 'NotSupportedError')); } pause() {} load() {} canPlayType() { return ''; } get paused() { return true; } }
reflect(HTMLMediaElement, 'src', 'u');
// --- <canvas> --------------------------------------------------------------------------------------------
// Its pixels are kept in C (canvas.c); here, what a context remembers, and its paths: numbers, 0 x y (go there),
// 1 x y (a line), 2 and three points (a curve), 3 (closed), already where the pixels are.
const OPS = ['source-over', 'source-in', 'source-out', 'source-atop', 'destination-over', 'destination-in', 'destination-out',
	'destination-atop', 'lighter', 'copy', 'xor', 'multiply', 'screen', 'darken', 'lighten'];
const colours = new Map();
function rgba(v) {	// a colour as a number, R lowest; undefined: it is none
	v = str(v).trim().toLowerCase();
	let r = colours.get(v);
	if (r !== undefined) return r;
	const of = (r, g, b, a = 1) => { const c = x => Math.max(0, Math.min(255, Math.round(x))); return (c(r) | c(g) << 8 | c(b) << 16 | c(a * 255) << 24) >>> 0; };
	let m;
	if ((m = /^#([0-9a-f]{3,8})$/.exec(v)) && m[1].length !== 5 && m[1].length !== 7) {
		const h = m[1].length < 5 ? [...m[1]].map(x => x + x).join('') : m[1], n = i => parseInt(h.slice(i, i + 2), 16);
		r = of(n(0), n(2), n(4), h.length > 6 ? n(6) / 255 : 1);
	} else if ((m = /^(rgb|hsl)a?\(([^)]*)\)$/.exec(v))) {
		const l = m[2].split(/[\s,\/]+/).filter(x => x), n = (x, f) => x.endsWith('%') ? parseFloat(x) * f / 100 : parseFloat(x), A = l[3] === undefined ? 1 : n(l[3], 1);
		if (l.length < 3) return undefined;
		if (m[1] === 'rgb') r = of(n(l[0], 255), n(l[1], 255), n(l[2], 255), A);
		else {
			const H = ((parseFloat(l[0]) * (/turn$/.test(l[0]) ? 360 : /rad$/.test(l[0]) ? 180 / Math.PI : 1)) % 360 + 360) % 360, S = parseFloat(l[1]) / 100, L = parseFloat(l[2]) / 100,
				f = k => { k = (k + H / 30) % 12; return 255 * (L - S * Math.min(L, 1 - L) * Math.max(-1, Math.min(k - 3, 9 - k, 1))); };
			r = of(f(0), f(8), f(4), A);
		}
	} else if (v === 'transparent') r = 0;
	else if (v === 'currentcolor') r = 0xFF000000;
	else { const c = /^[a-z]+$/.test(v) ? M.color(v) : -1; if (c < 0) return undefined; r = of(c >> 16 & 255, c >> 8 & 255, c & 255); }
	if (r !== r) return undefined;
	if (colours.size > 500) colours.clear();
	colours.set(v, r);
	return r;
}
const mul = (m, n) => [m[0] * n[0] + m[2] * n[1], m[1] * n[0] + m[3] * n[1], m[0] * n[2] + m[2] * n[3], m[1] * n[2] + m[3] * n[3],
	m[0] * n[4] + m[2] * n[5] + m[4], m[1] * n[4] + m[3] * n[5] + m[5]];
function inverse(m) {
	const d = m[0] * m[3] - m[1] * m[2];
	return d ? [m[3] / d, -m[1] / d, -m[2] / d, m[0] / d, (m[2] * m[5] - m[3] * m[4]) / d, (m[1] * m[4] - m[0] * m[5]) / d] : [0, 0, 0, 0, 0, 0];
}
function moved(p, m) {
	if (m[0] === 1 && m[1] === 0 && m[2] === 0 && m[3] === 1 && m[4] === 0 && m[5] === 0) return p;
	const o = new Array(p.length);
	for (let i = 0; i < p.length;) {
		const k = o[i] = p[i++];
		for (let n = k === 2 ? 3 : k === 3 ? 0 : 1; n--; i += 2) { o[i] = m[0] * p[i] + m[2] * p[i + 1] + m[4]; o[i + 1] = m[1] * p[i] + m[3] * p[i + 1] + m[5]; }
	}
	return o;
}
const fin = (...a) => { for (const x of a) if (!Number.isFinite(+x)) return false; return true; };
class PathMaker {	// _p its numbers, _x _y where it is (as it was told), _m what moves it
	_new() { this._p = []; this._x = this._y = this._sx = this._sy = 0; this._any = false; }
	_add(k, ...a) {
		const m = this._m, p = this._p;
		p.push(k);
		for (let i = 0; i < a.length; i += 2) if (m) p.push(m[0] * a[i] + m[2] * a[i + 1] + m[4], m[1] * a[i] + m[3] * a[i + 1] + m[5]); else p.push(a[i], a[i + 1]);
		if (a.length) { this._x = a[a.length - 2]; this._y = a[a.length - 1]; }
		this._any = true;
	}
	moveTo(x, y) { if (!fin(x, y)) return; this._add(0, +x, +y); this._sx = +x; this._sy = +y; }
	lineTo(x, y) { if (!fin(x, y)) return; if (this._any) this._add(1, +x, +y); else this.moveTo(x, y); }
	bezierCurveTo(a, b, c, d, x, y) { if (!fin(a, b, c, d, x, y)) return; if (!this._any) this.moveTo(a, b); this._add(2, +a, +b, +c, +d, +x, +y); }
	quadraticCurveTo(a, b, x, y) {
		if (!fin(a, b, x, y)) return;
		if (!this._any) this.moveTo(a, b);
		a = +a; b = +b; x = +x; y = +y;
		this._add(2, this._x + (a - this._x) * 2 / 3, this._y + (b - this._y) * 2 / 3, x + (a - x) * 2 / 3, y + (b - y) * 2 / 3, x, y);
	}
	closePath() { if (!this._any) return; this._add(3); this._x = this._sx; this._y = this._sy; }
	rect(x, y, w, h) { if (!fin(x, y, w, h)) return; x = +x; y = +y; w = +w; h = +h; this.moveTo(x, y); this.lineTo(x + w, y); this.lineTo(x + w, y + h); this.lineTo(x, y + h); this.closePath(); this.moveTo(x, y); }
	roundRect(x, y, w, h, r = 0) {
		if (!fin(x, y, w, h)) return;
		r = (Array.isArray(r) ? r : [r]).map(q => typeof q === 'object' ? q.x || 0 : +q);
		let [a, b = a, c = a, d = b] = r;
		const k = Math.min(1, ...[[a + b, w], [c + d, w], [a + d, h], [b + c, h]].map(([q, l]) => q > 0 ? Math.abs(l) / q : 1));
		a *= k; b *= k; c *= k; d *= k;
		const e = 0.5523;
		this.moveTo(x + a, y); this.lineTo(x + w - b, y); this.bezierCurveTo(x + w - b + b * e, y, x + w, y + b - b * e, x + w, y + b);
		this.lineTo(x + w, y + h - c); this.bezierCurveTo(x + w, y + h - c + c * e, x + w - c + c * e, y + h, x + w - c, y + h);
		this.lineTo(x + d, y + h); this.bezierCurveTo(x + d - d * e, y + h, x, y + h - d + d * e, x, y + h - d);
		this.lineTo(x, y + a); this.bezierCurveTo(x, y + a - a * e, x + a - a * e, y, x + a, y); this.closePath();
	}
	arc(x, y, r, a, b, back) { this.ellipse(x, y, r, r, 0, a, b, back); }
	ellipse(x, y, rx, ry, turn, a, b, back) {
		if (!fin(x, y, rx, ry, turn, a, b)) return;
		if (rx < 0 || ry < 0) throw new DOMException('a negative radius', 'IndexSizeError');
		x = +x; y = +y; a = +a; b = +b;
		const T = 2 * Math.PI, c = Math.cos(turn), s = Math.sin(turn);
		let d = back ? a - b : b - a;
		d = d >= T ? T : ((d % T) + T) % T;
		if (back) d = -d;
		const n = Math.max(1, Math.ceil(Math.abs(d) / (Math.PI / 2) - 1e-6)), q = d / n, k = 4 / 3 * Math.tan(q / 4),
			at = (u, v) => [x + u * rx * c - v * ry * s, y + u * rx * s + v * ry * c];
		let C = Math.cos(a), S = Math.sin(a);
		this.lineTo(...at(C, S));
		for (let i = 1; i <= n && d; i++) {
			const C2 = Math.cos(a + q * i), S2 = Math.sin(a + q * i);
			this._add(2, ...at(C - k * S, S + k * C), ...at(C2 + k * S2, S2 - k * C2), ...at(C2, S2));
			C = C2; S = S2;
		}
	}
	arcTo(x1, y1, x2, y2, r) {
		if (!fin(x1, y1, x2, y2, r)) return;
		if (!this._any) this.moveTo(x1, y1);
		const ax = this._x - x1, ay = this._y - y1, bx = x2 - x1, by = y2 - y1, la = Math.hypot(ax, ay), lb = Math.hypot(bx, by), cr = ax * by - ay * bx;
		if (!la || !lb || !r || Math.abs(cr) < 1e-9 * la * lb) return this.lineTo(x1, y1);
		const half = Math.acos(Math.max(-1, Math.min(1, (ax * bx + ay * by) / (la * lb)))) / 2, t = r / Math.tan(half), h = r / Math.sin(half),
			ux = ax / la + bx / lb, uy = ay / la + by / lb, lu = Math.hypot(ux, uy), cx = x1 + ux / lu * h, cy = y1 + uy / lu * h,
			px = x1 + ax / la * t, py = y1 + ay / la * t, qx = x1 + bx / lb * t, qy = y1 + by / lb * t;
		this.arc(cx, cy, r, Math.atan2(py - cy, px - cx), Math.atan2(qy - cy, qx - cx), cr > 0);
	}
}
class Path2D extends PathMaker {
	constructor(d) { super(); this._new(); if (d instanceof Path2D) { Object.assign(this, d); this._p = d._p.slice(); } else if (d !== undefined) this._svg(str(d)); }
	addPath(p, t) { const q = moved(p._p, t ? [t.a ?? t.m11 ?? 1, t.b ?? t.m12 ?? 0, t.c ?? t.m21 ?? 0, t.d ?? t.m22 ?? 1, t.e ?? t.m41 ?? 0, t.f ?? t.m42 ?? 0] : [1, 0, 0, 1, 0, 0]); for (const x of q) this._p.push(x); this._any ||= p._any; }
	_svg(d) {
		const T = d.match(/[a-zA-Z]|[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?/g) ?? [], N = { m: 2, l: 2, h: 1, v: 1, c: 6, s: 4, q: 4, t: 2, a: 7, z: 0 };
		let i = 0, k = '', px = 0, py = 0, was = '';
		while (i < T.length) {
			if (/[a-zA-Z]/.test(T[i])) k = T[i++]; else if (!k || k === 'z' || k === 'Z') return;
			const l = k.toLowerCase(), n = N[l], a = T.slice(i, i + n).map(Number), X = this._x, Y = this._y;
			if (n === undefined || a.length < n || a.some(v => v !== v)) return;
			i += n;
			if (k === l && l !== 'z') for (let j = l === 'a' ? 5 : 0; j < n; j++) a[j] += l === 'h' ? X : l === 'v' ? Y : (j - (l === 'a' ? 5 : 0)) % 2 ? Y : X;
			if (l === 'm') { this.moveTo(a[0], a[1]); k = k === 'm' ? 'l' : 'L'; }
			else if (l === 'l') this.lineTo(a[0], a[1]);
			else if (l === 'h') this.lineTo(a[0], Y);
			else if (l === 'v') this.lineTo(X, a[0]);
			else if (l === 'c') { this.bezierCurveTo(...a); px = a[2]; py = a[3]; }
			else if (l === 's') { const c = was === 'c' || was === 's'; this.bezierCurveTo(c ? 2 * X - px : X, c ? 2 * Y - py : Y, ...a); px = a[0]; py = a[1]; }
			else if (l === 'q') { this.quadraticCurveTo(...a); px = a[0]; py = a[1]; }
			else if (l === 't') { const q = was === 'q' || was === 't'; px = q ? 2 * X - px : X; py = q ? 2 * Y - py : Y; this.quadraticCurveTo(px, py, a[0], a[1]); }
			else if (l === 'a') this._arc(X, Y, ...a);
			else this.closePath();
			was = l;
		}
	}
	_arc(x1, y1, rx, ry, turn, big, sweep, x2, y2) {
		rx = Math.abs(rx); ry = Math.abs(ry);
		if (!rx || !ry) return this.lineTo(x2, y2);
		const t = turn * Math.PI / 180, c = Math.cos(t), s = Math.sin(t), dx = (x1 - x2) / 2, dy = (y1 - y2) / 2, u = c * dx + s * dy, v = c * dy - s * dx,
			l = u * u / (rx * rx) + v * v / (ry * ry);
		if (l > 1) { rx *= Math.sqrt(l); ry *= Math.sqrt(l); }
		const q = rx * rx * v * v + ry * ry * u * u, k = q ? Math.sqrt(Math.max(0, (rx * rx * ry * ry - q) / q)) * (!!big === !!sweep ? -1 : 1) : 0,
			cu = k * rx * v / ry, cv = -k * ry * u / rx;
		this.ellipse(c * cu - s * cv + (x1 + x2) / 2, s * cu + c * cv + (y1 + y2) / 2, rx, ry, t, Math.atan2((v - cv) / ry, (u - cu) / rx), Math.atan2((-v - cv) / ry, (-u - cu) / rx), !sweep);
	}
}
class CanvasGradient {
	addColorStop(at, c) {
		c = rgba(c);
		if (!(at >= 0 && at <= 1)) throw new DOMException('a stop outside 0 to 1', 'IndexSizeError');
		if (c === undefined) throw new DOMException('not a colour', 'SyntaxError');
		let i = this._s.length;
		while (i && this._s[i - 1][0] > at) i--;
		this._s.splice(i, 0, [+at, c]);
	}
	_of(m) {
		const i = inverse(m), [x0, y0, a, b, c, d] = this._a, o = [this._k];
		if (this._k === 1) {
			const dx = a - x0, dy = b - y0, l = dx * dx + dy * dy;
			if (!l) return 0;
			o.push(0, (i[0] * dx + i[1] * dy) / l, 0, (i[2] * dx + i[3] * dy) / l, 0, ((i[4] - x0) * dx + (i[5] - y0) * dy) / l);
		} else {
			if (!(d > 0)) return 0;
			o.push(i[0] / d, i[1] / d, i[2] / d, i[3] / d, (i[4] - b) / d, (i[5] - c) / d);
		}
		for (const [at, col] of this._s) o.push(this._k === 1 ? at : (a + (d - a) * at) / d, col & 255, col >>> 8 & 255, col >>> 16 & 255, col >>> 24);
		return this._s.length ? new Float32Array(o) : 0;
	}
}
class CanvasPattern { setTransform() {} }
class TextMetrics {}
class ImageData {
	constructor(a, w, h) {
		if (typeof a === 'object') { hide(this, '_d', a); this.width = w; this.height = h ?? a.length / 4 / w; } else { this.width = a | 0; this.height = w | 0; hide(this, '_d', new Uint8ClampedArray(this.width * this.height * 4)); }
		if (!(this.width > 0 && this.height > 0)) throw new DOMException('no size', 'IndexSizeError');
	}
	get data() { return this._d; } get colorSpace() { return 'srgb'; }
}
const START = { m: [1, 0, 0, 1, 0, 0], fillStyle: '#000000', strokeStyle: '#000000', lineWidth: 1, lineCap: 'butt', lineJoin: 'miter', miterLimit: 10, lineDashOffset: 0, dash: [],
	globalAlpha: 1, op: 0, font: '10px sans-serif', f: [0, 10], textAlign: 'start', textBaseline: 'alphabetic', imageSmoothingEnabled: true, clip: [],
	shadowColor: 'rgba(0, 0, 0, 0)', shadowBlur: 0, shadowOffsetX: 0, shadowOffsetY: 0, filter: 'none', direction: 'inherit', imageSmoothingQuality: 'low', letterSpacing: '0px', fontKerning: 'auto' };
class CanvasRenderingContext2D extends PathMaker {
	constructor(e) { super(); hide(this, '_e', e); hide(this, '_s', null); hide(this, '_c', null); this._reset(); }
	get canvas() { return this._e; }
	_reset() { hide(this, '_s', { ...START }); hide(this, '_old', []); this._new(); hide(this, '_c', M.cvnew(this._e._id ?? 0, this._e.width, this._e.height)); hide(this, '_w', this._e.width); hide(this, '_h', this._e.height); }
	_new() { for (const k of ['_p', '_x', '_y', '_sx', '_sy', '_any']) hide(this, k, 0); super._new(); }
	get _m() { return this._s.m; }
	_ok() { if (this._e.width !== this._w || this._e.height !== this._h) this._reset(); return this._c; }
	reset() { this._reset(); }
	save() { this._old.push({ ...this._s }); }
	restore() { const o = this._old.pop(); if (!o) return; const c = this._s.clip; hide(this, '_s', o); if (o.clip !== c && this._c) { M.cvclip(this._c, null); for (const [p, e] of o.clip) M.cvclip(this._c, p, e); } }
	scale(x, y) { if (fin(x, y)) this._s.m = mul(this._s.m, [+x, 0, 0, +y, 0, 0]); }
	rotate(a) { if (fin(a)) this._s.m = mul(this._s.m, [Math.cos(a), Math.sin(a), -Math.sin(a), Math.cos(a), 0, 0]); }
	translate(x, y) { if (fin(x, y)) this._s.m = mul(this._s.m, [1, 0, 0, 1, +x, +y]); }
	transform(a, b, c, d, e, f) { if (fin(a, b, c, d, e, f)) this._s.m = mul(this._s.m, [+a, +b, +c, +d, +e, +f]); }
	setTransform(a, b, c, d, e, f) {
		if (a === undefined) a = {};
		if (typeof a === 'object') ({ a = 1, b = 0, c = 0, d = 1, e = 0, f = 0 } = a);
		if (fin(a, b, c, d, e, f)) this._s.m = [+a, +b, +c, +d, +e, +f];
	}
	resetTransform() { this._s.m = [1, 0, 0, 1, 0, 0]; }
	getTransform() { const [a, b, c, d, e, f] = this._s.m; return { a, b, c, d, e, f, m11: a, m12: b, m21: c, m22: d, m41: e, m42: f, is2D: true, isIdentity: a === 1 && b === 0 && c === 0 && d === 1 && e === 0 && f === 0 }; }
	get currentTransform() { return this.getTransform(); }
	beginPath() { this._new(); }
	_look(stroke, eo) { const s = this._s, k = Math.sqrt(Math.abs(s.m[0] * s.m[3] - s.m[1] * s.m[2]));
		return new Float32Array([stroke, eo, s.globalAlpha, s.op, s.lineWidth * k, { butt: 0, round: 1, square: 2 }[s.lineCap], { miter: 0, round: 1, bevel: 2 }[s.lineJoin], s.miterLimit, s.lineDashOffset * k, ...(stroke ? s.dash.map(d => d * k) : [])]); }
	_draw(p, stroke, eo) {
		const c = this._ok(), v = stroke ? this._s.strokeStyle : this._s.fillStyle;
		if (!c || !p.length) return;
		const f = p instanceof Float32Array ? p : new Float32Array(p);
		if (v instanceof CanvasPattern) return this._tiles(f, eo, v);
		M.cvpath(c, f, this._look(stroke, eo), v instanceof CanvasGradient ? v._of(this._s.m) : rgba(v) ?? 0xFF000000);
	}
	_tiles(f, eo, v) {	// (a stroke's too: what it goes round)
		const s = this._s, z = M.cvdraw(this._c, v._i, null, null, 1, 0, false);
		if (!z) return;
		this.save();
		this._cut(f, eo);
		const i = inverse(s.m), c = [[0, 0], [this._w, 0], [0, this._h], [this._w, this._h]].map(([x, y]) => [i[0] * x + i[2] * y + i[4], i[1] * x + i[3] * y + i[5]]), lo = n => Math.min(...c.map(q => q[n])), hi = n => Math.max(...c.map(q => q[n])),
			X = v._r === 'repeat' || v._r === 'repeat-x', Y = v._r === 'repeat' || v._r === 'repeat-y';
		const x0 = X ? Math.floor(lo(0) / z[0]) : 0, x1 = X ? Math.ceil(hi(0) / z[0]) : 1, y0 = Y ? Math.floor(lo(1) / z[1]) : 0, y1 = Y ? Math.ceil(hi(1) / z[1]) : 1;
		if ((x1 - x0) * (y1 - y0) < 20000) for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) this._pic(v._i, [0, 0, z[0], z[1]], mul(s.m, [1, 0, 0, 1, x * z[0], y * z[1]]));
		this.restore();
	}
	_cut(f, eo) { const s = this._s; M.cvclip(this._c, f, eo); s.clip = [...s.clip, [f, eo]]; }
	_args(a, b) { const p = a instanceof Path2D; return [p ? moved(a._p, this._s.m) : this._p, (p ? b : a) === 'evenodd']; }
	fill(a, b) { const [p, eo] = this._args(a, b); this._draw(p, false, eo); }
	stroke(a) { this._draw(this._args(a)[0], true, false); }
	clip(a, b) { if (!this._ok()) return; const [p, eo] = this._args(a, b); this._cut(new Float32Array(p), eo); }
	_box(x, y, w, h) { const p = new Path2D(); p.rect(x, y, w, h); return moved(p._p, this._s.m); }
	fillRect(x, y, w, h) {
		const c = this._ok(), s = this._s, m = s.m;
		if (!c || !fin(x, y, w, h)) return;
		if (!m[1] && !m[2] && typeof s.fillStyle === 'string' && M.cvrect(c, m[0] * x + m[4], m[3] * y + m[5], m[0] * w, m[3] * h, rgba(s.fillStyle) ?? 0, s.globalAlpha, s.op)) return;
		this._draw(this._box(x, y, w, h), false, false);
	}
	strokeRect(x, y, w, h) { if (fin(x, y, w, h)) this._draw(this._box(x, y, w, h), true, false); }
	clearRect(x, y, w, h) {
		const c = this._ok(), m = this._s.m;
		if (!c || !fin(x, y, w, h)) return;
		if (!m[1] && !m[2] && M.cvrect(c, m[0] * x + m[4], m[3] * y + m[5], m[0] * w, m[3] * h, 0xFF000000, 1, 6)) return;
		const l = this._look(false, false); l[2] = 1; l[3] = 6;
		M.cvpath(c, new Float32Array(this._box(x, y, w, h)), l, 0xFF000000);
	}
	createLinearGradient(...a) { const g = new CanvasGradient(); hide(g, '_k', 1); hide(g, '_a', a.map(Number)); hide(g, '_s', []); return g; }
	createRadialGradient(x0, y0, r0, x1, y1, r1) { const g = new CanvasGradient(); hide(g, '_k', 2); hide(g, '_a', [+x0, +y0, +r0, +x1, +y1, +r1]); hide(g, '_s', []); return g; }
	createConicGradient(a, x, y) { return this.createRadialGradient(x, y, 0, x, y, 1); }
	createPattern(i, r) { const p = new CanvasPattern(), from = source(i); if (from === null) return null; hide(p, '_i', from); hide(p, '_r', r || 'repeat'); return p; }
	getLineDash() { return this._s.given ?? []; }
	setLineDash(l) { l = [...l].map(Number); if (l.some(x => !(x >= 0))) return; if (l.length % 2) l = [...l, ...l]; this._s.given = l; this._s.dash = l.some(x => x) ? l : []; }
	// (the size, whether bold, slanted or of one width; the letters are the browser's own)
	get font() { return this._s.font; }
	set font(v) {
		const m = /(?:^|\s)([\d.]+)(px|pt|em|rem|%)(?:\s*\/\s*\S+)?\s+(.+)$/.exec(v = str(v).trim());
		if (!m) return;
		const w = v.slice(0, m.index), size = m[1] * { px: 1, pt: 4 / 3, em: 16, rem: 16, '%': 0.16 }[m[2]];
		this._s.font = v; this._s.f = [(/bold|[6-9]00/.test(w) ? 1 : 0) | (/italic|oblique/.test(w) ? 2 : 0) | (/mono|courier|consol/i.test(m[3]) ? 4 : 0), size];
	}
	measureText(t) {
		const [k, z] = this._s.f, w = M.cvtext(k, z, str(t), false), r = new TextMetrics(), l = { center: w / 2, right: w, end: w }[this._s.textAlign] ?? 0;
		return Object.assign(r, { width: w, actualBoundingBoxLeft: l, actualBoundingBoxRight: w - l, actualBoundingBoxAscent: z * 0.73, actualBoundingBoxDescent: z * 0.21, fontBoundingBoxAscent: z * 0.905, fontBoundingBoxDescent: z * 0.212,
			emHeightAscent: z * 0.8, emHeightDescent: z * 0.2, hangingBaseline: z * 0.73, alphabeticBaseline: 0, ideographicBaseline: -z * 0.21 });
	}
	_say(t, x, y, max, stroke) {
		if (!this._ok() || !fin(x, y)) return;
		const s = this._s, [k, z] = s.f, b = M.cvtext(k, z, t = str(t).replace(/[\t\n\f\r]/g, ' '), true);
		if (!b) return;
		const w = M.cvtext(k, z, t, false), q = max !== undefined && max < w ? max / w : 1, l = { center: 0.5, right: 1, end: 1 }[s.textAlign] ?? 0,
			up = { top: 0.905, hanging: 0.73, middle: 0.346, bottom: -0.212, ideographic: -0.212 }[s.textBaseline] ?? 0;
		this._draw(moved(new Float32Array(b), mul(s.m, [q, 0, 0, 1, x - w * q * l, +y + z * up])), stroke, false);
	}
	fillText(t, x, y, max) { this._say(t, x, y, max, false); }
	strokeText(t, x, y, max) { this._say(t, x, y, max, true); }
	_pic(from, part, m) { const s = this._s; return M.cvdraw(this._c, from, new Float32Array(part), new Float32Array(m), s.globalAlpha, s.op, s.imageSmoothingEnabled); }
	drawImage(i, ...a) {
		const from = source(i);
		if (from === null || !this._ok() || !fin(...a)) return;
		const z = M.cvdraw(this._c, from, null, null, 1, 0, false);
		if (!z) return;
		let [sx, sy, sw, sh, x, y, w, h] = a.length > 4 ? a.map(Number) : [0, 0, z[0], z[1], +a[0], +a[1], +(a[2] ?? i.width ?? z[0]), +(a[3] ?? i.height ?? z[1])];
		if (a.length > 4 && i.width && i.naturalWidth === undefined) { /* (a canvas: its own pixels) */ }
		if (!sw || !sh || !w || !h) return;
		this._pic(from, [sx, sy, sw, sh], mul(this._s.m, [w / sw, 0, 0, h / sh, x - sx * w / sw, y - sy * h / sh]));
	}
	createImageData(a, b) { return typeof a === 'object' ? new ImageData(a.width, a.height) : new ImageData(Math.abs(a), Math.abs(b)); }
	getImageData(x, y, w, h) { const b = this._ok() && M.cvget(this._c, x, y, w, h); if (!b) throw new DOMException('no such part', 'IndexSizeError'); return new ImageData(new Uint8ClampedArray(b), w, h); }
	putImageData(d, x, y, l = 0, t = 0, w = d.width, h = d.height) { if (this._ok()) M.cvput(this._c, d.data, d.width, x, y, l, t, l + w, t + h); }
	isPointInPath(...a) {
		const p = a[0] instanceof Path2D ? moved(a.shift()._p, this._s.m) : this._p, [x, y, rule] = a;
		let n = 0, X = 0, Y = 0, sx = 0, sy = 0;
		const to = (u, v) => { if ((Y <= y) !== (v <= y) && x < X + (y - Y) * (u - X) / (v - Y)) n += v > Y ? 1 : -1; X = u; Y = v; };
		for (let i = 0; i < p.length;) {
			const k = p[i++];
			if (k === 0) { to(sx, sy); X = sx = p[i++]; Y = sy = p[i++]; } else if (k === 1) to(p[i++], p[i++]); else if (k === 3) to(sx, sy);
			else { const x0 = X, y0 = Y, [a, b, c, d, e, f] = p.slice(i, i += 6); for (let j = 1; j <= 12; j++) { const t = j / 12, u = 1 - t; to(u * u * u * x0 + 3 * u * u * t * a + 3 * u * t * t * c + t * t * t * e, u * u * u * y0 + 3 * u * u * t * b + 3 * u * t * t * d + t * t * t * f); } }
		}
		to(sx, sy);
		return rule === 'evenodd' ? n % 2 !== 0 : n !== 0;
	}
	isPointInStroke() { return false; }
	getContextAttributes() { return { alpha: true, desynchronized: false, colorSpace: 'srgb', willReadFrequently: false }; }
	isContextLost() { return false; }
	drawFocusIfNeeded() {}
	get globalCompositeOperation() { return OPS[this._s.op]; } set globalCompositeOperation(v) { const i = OPS.indexOf(v); if (i >= 0) this._s.op = i; }
}
for (const k of ['fillStyle', 'strokeStyle']) Object.defineProperty(CanvasRenderingContext2D.prototype, k, { configurable: true, enumerable: true,
	get() { const v = this._s[k]; if (typeof v !== 'string') return v; const c = rgba(v), h = n => (c >>> n & 255).toString(16).padStart(2, '0'); return c >>> 24 === 255 ? '#' + h(0) + h(8) + h(16) : `rgba(${c & 255}, ${c >>> 8 & 255}, ${c >>> 16 & 255}, ${+((c >>> 24) / 255).toFixed(3)})`; },
	set(v) { if (v instanceof CanvasGradient || v instanceof CanvasPattern) this._s[k] = v; else if (rgba(v) !== undefined) this._s[k] = str(v); } });
for (const [k, ok] of Object.entries({ lineWidth: v => v > 0, miterLimit: v => v > 0, lineDashOffset: v => true, globalAlpha: v => v >= 0 && v <= 1, shadowBlur: v => v >= 0, shadowOffsetX: v => true, shadowOffsetY: v => true }))
	Object.defineProperty(CanvasRenderingContext2D.prototype, k, { configurable: true, enumerable: true, get() { return this._s[k]; }, set(v) { v = +v; if (Number.isFinite(v) && ok(v)) this._s[k] = v; } });
for (const [k, l] of Object.entries({ lineCap: ['butt', 'round', 'square'], lineJoin: ['miter', 'round', 'bevel'], textAlign: ['start', 'end', 'left', 'right', 'center'],
	textBaseline: ['top', 'hanging', 'middle', 'alphabetic', 'ideographic', 'bottom'], imageSmoothingEnabled: null, shadowColor: null, filter: null, direction: null, imageSmoothingQuality: null, letterSpacing: null, fontKerning: null }))
	Object.defineProperty(CanvasRenderingContext2D.prototype, k, { configurable: true, enumerable: true, get() { return this._s[k]; }, set(v) { if (!l || l.includes(v)) this._s[k] = v; } });
const source = i => i instanceof HTMLCanvasElement || i instanceof OffscreenCanvas ? (i._ctx ? i._ctx._ok() : null) : i instanceof Element ? i._id : null;
const png = c => c._ctx && c._ctx._ok() ? new Uint8Array(M.cvpng(c._ctx._c)) : null;
class OffscreenCanvas extends EventTarget {
	constructor(w, h) { super(); this.width = w | 0; this.height = h | 0; hide(this, '_ctx', null); }
	getContext(k) { if (k !== '2d' || !M.cvnew) return null; if (!this._ctx) this._ctx = new CanvasRenderingContext2D(this); return this._ctx; }
	convertToBlob() { return Promise.resolve(new Blob([png(this) ?? ''], { type: 'image/png' })); }
}
class HTMLCanvasElement extends HTMLElement {
	getContext(k) { if (k !== '2d' || !M.cvnew) return null; if (!this._ctx) hide(this, '_ctx', new CanvasRenderingContext2D(this)); return this._ctx; }
	toDataURL() { const b = png(this); if (!b) return 'data:,'; let s = ''; for (let i = 0; i < b.length; i += 8192) s += String.fromCharCode(...b.subarray(i, i + 8192)); return 'data:image/png;base64,' + btoa(s); }
	toBlob(f) { const b = png(this); setTimeout(() => f(b ? new Blob([b], { type: 'image/png' }) : null), 0); }
}
for (const [k, d] of [['width', 300], ['height', 150]]) Object.defineProperty(HTMLCanvasElement.prototype, k, { configurable: true, enumerable: true,
	get() { const v = parseInt(this.getAttribute(k), 10); return v >= 0 ? v : d; },
	set(v) { this.setAttribute(k, Math.max(0, v | 0)); if (this._ctx) this._ctx._reset(); } });
class HTMLIFrameElement extends HTMLElement { get contentWindow() { return null; } get contentDocument() { return null; } }
reflect(HTMLIFrameElement, 'src', 'u'); reflect(HTMLIFrameElement, 'srcdoc'); reflect(HTMLIFrameElement, 'name');
class HTMLTableElement extends HTMLElement { get rows() { return listOf(select(this, 'tr', false)); } get tBodies() { return this.getElementsByTagName('tbody'); }
	insertRow(i = -1) { const b = this.tBodies[0] || this.appendChild(document.createElement('tbody')), r = document.createElement('tr'); b.insertBefore(r, i < 0 ? null : b.children[i] ?? null); return r; }
	deleteRow(i) { const r = this.rows; r[i < 0 ? r.length - 1 : i]?.remove(); } }
class HTMLTableRowElement extends HTMLElement { get cells() { return listOf(this.children.filter(e => /^t[dh]$/.test(e.localName))); } get rowIndex() { const t = this.closest('table'); return t ? t.rows.indexOf(this) : -1; }
	insertCell(i = -1) { const c = document.createElement('td'); this.insertBefore(c, i < 0 ? null : this.cells[i] ?? null); return c; } }
class HTMLDetailsElement extends HTMLElement {} reflect(HTMLDetailsElement, 'open', 'b');
class HTMLMetaElement extends HTMLElement {} reflect(HTMLMetaElement, 'content'); reflect(HTMLMetaElement, 'name');
const plain = n => ({ [n]: class extends HTMLElement {} })[n];
const Others = {};
for (const n of ['Body', 'Head', 'Html', 'Div', 'Span', 'Paragraph', 'Heading', 'UList', 'OList', 'LI', 'TableCell', 'TableSection', 'Title', 'BR', 'HR', 'Pre', 'FieldSet', 'Legend', 'Video', 'Audio', 'Unknown', 'Picture', 'Data', 'Time', 'Output', 'Progress', 'Meter', 'Source', 'Object', 'Base'])
	Others['HTML' + n + 'Element'] = n === 'Video' || n === 'Audio' ? ({ [n]: class extends HTMLMediaElement {} })[n] : plain('HTML' + n + 'Element');
class SVGElement extends HTMLElement { get className() { return { baseVal: this.getAttribute('class') ?? '', animVal: '' }; } }
const CLASSES = { __proto__: null, input: HTMLInputElement, textarea: HTMLTextAreaElement, button: HTMLButtonElement, select: HTMLSelectElement, option: HTMLOptionElement,
	form: HTMLFormElement, label: HTMLLabelElement, a: HTMLAnchorElement, area: HTMLAnchorElement, img: HTMLImageElement, script: HTMLScriptElement, link: HTMLLinkElement,
	style: HTMLStyleElement, template: HTMLTemplateElement, slot: HTMLSlotElement, dialog: HTMLDialogElement, canvas: HTMLCanvasElement, iframe: HTMLIFrameElement, table: HTMLTableElement,
	tr: HTMLTableRowElement, details: HTMLDetailsElement, meta: HTMLMetaElement, svg: SVGElement, body: Others.HTMLBodyElement, head: Others.HTMLHeadElement,
	html: Others.HTMLHtmlElement, div: Others.HTMLDivElement, span: Others.HTMLSpanElement, p: Others.HTMLParagraphElement, ul: Others.HTMLUListElement, ol: Others.HTMLOListElement,
	li: Others.HTMLLIElement, td: Others.HTMLTableCellElement, th: Others.HTMLTableCellElement, tbody: Others.HTMLTableSectionElement, title: Others.HTMLTitleElement,
	video: Others.HTMLVideoElement, audio: Others.HTMLAudioElement, pre: Others.HTMLPreElement, data: Others.HTMLDataElement, time: Others.HTMLTimeElement,
	output: Others.HTMLOutputElement, progress: Others.HTMLProgressElement, meter: Others.HTMLMeterElement,
	h1: Others.HTMLHeadingElement, h2: Others.HTMLHeadingElement, h3: Others.HTMLHeadingElement, h4: Others.HTMLHeadingElement };

// scripts put in by innerHTML don't run (HTML says so); by appendChild they do
const markRun = id => { for (const i of M.find(id, 't', 'script')) if (!M.get(i, 'type')) M.set(i, 'type', 'text/plain'); };
function fragment(h, inTag) { const f = new DocumentFragment(); M.parse(f._id, str(h), inTag ?? 'div'); markRun(f._id); return f; }

// --- custom elements ---------------------------------------------------------------------
const custom = new Map(), names = new Map(), defined = new Map();
let upgrading = null;
function preloaded(l) {			// a preload hint: nothing is fetched; the page hears "load" as if it were
	if (/^(modulepreload|preload|prefetch|preconnect|dns-prefetch)$/i.test(l.getAttribute('rel') ?? '')) setTimeout(() => fire(l, new Event('load')), 0);
}
function meet(n) {				// an element just put in the page, and those in it
	if (!(n instanceof Element)) return;
	if (n.localName === 'link') preloaded(n); else for (const i of M.find(n._id, 't', 'link')) preloaded(node(i));
	if (n.localName === 'slot') slotChanged(n._id); else for (const i of M.find(n._id, 't', 'slot')) if (M.assigned(i).length) slotChanged(i);
	if (!custom.size) return;
	alive(n);
	for (const i of M.find(n._id, 'u')) if (M.connected(i)) alive(node(i));	// (their names have a -: none HTML has)
}
const tplRoots = new Set();			// <template> contents' fragments: inert
function inTemplate(id) {			// in a <template>, or its content: nothing happens there
	if (tplRoots.size && tplRoots.has(M.top(id))) return true;
	for (let k = M.parent(id); k; k = M.parent(k)) if (M.type(k) === ELEM && M.name(k) === 'template') return true;
	return false;
}
function upgrade(n) {				// its definition's constructor run on it, then its attributes' callbacks
	const C = custom.get(n.localName);
	if (!C || n._up) return;
	hide(n, '_up', true);
	Object.setPrototypeOf(n, C.prototype);
	upgrading = n;
	try { Reflect.construct(C, []); } catch (e) { report(e); }
	upgrading = null;
	for (const a of C.observedAttributes ?? []) { const v = n.getAttribute(a); if (v !== null) call(n, 'attributeChangedCallback', a, null, v); }
}
function alive(n) {
	if (!custom.has(n.localName) || inTemplate(n._id)) return;
	upgrade(n);
	call(n, 'connectedCallback');
}
// (a callback only of an element whose constructor has run: not one in a <template>)
function call(n, f, ...a) { if (typeof n[f] === 'function' && (n._up || !custom.has(n.localName))) try { n[f](...a); } catch (e) { report(e); } }
const customElements = {
	define(n, C) {
		if (custom.has(n)) throw new DOMException(n + ' is defined already', 'NotSupportedError');
		custom.set(n, C); names.set(C, n);
		if (document.documentElement) for (const e of document.getElementsByTagName(n)) meet(e);
		if (defined.has(n)) defined.get(n)[1](C);
	},
	get: n => custom.get(n), getName: C => names.get(C) ?? null,
	whenDefined(n) { if (custom.has(n)) return Promise.resolve(custom.get(n)); if (!defined.has(n)) { let r; const p = new Promise(x => { r = x; }); defined.set(n, [p, r]); } return defined.get(n)[0]; },
	upgrade() {},
};

// --- watching ---------------------------------------------------------------------------------
const observers = new Set();
let telling = false;
class MutationObserver {
	constructor(f) { this._f = f; this._l = []; this._r = []; }
	observe(t, o = {}) { this._l.push([t, o]); observers.add(this); }
	disconnect() { this._l = []; this._r = []; observers.delete(this); }
	takeRecords() { const r = this._r; this._r = []; return r; }
}
function record(t, type, more) {
	let one = null;
	const attr = type === 'attributes';
	for (const o of observers) {
		const l = o._l;
		for (let i = 0; i < l.length; i++) {
			const [n, w] = l[i];
			if (attr ? !(w.attributes ?? (w.attributeFilter || w.attributeOldValue)) || (w.attributeFilter && !w.attributeFilter.includes(more.attributeName)) : !w[type]) continue;
			if (n !== t && !(w.subtree && M.within(n._id, t._id))) continue;
			o._r.push(one ??= { type, target: t, addedNodes: [], removedNodes: [], attributeName: null, oldValue: null, previousSibling: null, nextSibling: null, ...more });
			break;
		}
	}
	if (one && !telling) { telling = true; queueMicrotask(() => { telling = false; for (const x of observers) { const r = x.takeRecords(); if (r.length) try { x._f(r, x); } catch (e) { report(e); } } }); }
}
function changed(t, added, removed, type = 'childList') {
	if (custom.size && removed) for (const n of removed) gone(n);
	if (observers.size) record(t, type, type === 'childList' ? { addedNodes: listOf(added), removedNodes: listOf(removed) } : {});
}
function gone(n) { if (n instanceof Element) for (const x of [n, ...M.find(n._id, 'u').map(node)]) if (custom.has(x.localName)) call(x, 'disconnectedCallback'); }
function attrChanged(e, n, old, v) {
	if (custom.size) { const C = custom.get(e.localName); if (C && C.observedAttributes?.includes(n)) call(e, 'attributeChangedCallback', n, old, v); }
	if (observers.size) record(e, 'attributes', { attributeName: n, oldValue: old });
}
// (nothing is followed as the page scrolls: all is taken to be in sight, once)
class IntersectionObserver {
	constructor(f) { this._f = f; } get root() { return null; } get thresholds() { return [0]; }
	observe(t) { setTimeout(() => this._f && this._f([{ target: t, isIntersecting: true, intersectionRatio: 1, boundingClientRect: t.getBoundingClientRect(), intersectionRect: t.getBoundingClientRect(), rootBounds: null, time: M.now() }], this), 0); }
	unobserve() {} disconnect() { this._f = null; } takeRecords() { return []; }
}
class ResizeObserver { constructor(f) { this._f = f; } observe(t) { setTimeout(() => this._f && this._f([{ target: t, contentRect: t.getBoundingClientRect(), borderBoxSize: [], contentBoxSize: [] }], this), 0); } unobserve() {} disconnect() { this._f = null; } }
class PerformanceObserver { observe() {} disconnect() {} takeRecords() { return []; } static supportedEntryTypes = []; }

// --- URLs -------------------------------------------------------------------------------------------
class URLSearchParams {
	constructor(q = '') {
		hide(this, '_l', []); hide(this, '_u', null);
		if (typeof q === 'object' && q !== null) for (const [k, v] of q[Symbol.iterator] ? q : Object.entries(q)) this._l.push([str(k), str(v)]);
		else for (const p of str(q).replace(/^\?/, '').split('&')) if (p) { const i = p.indexOf('='), d = s => { s = s.replace(/\+/g, ' '); try { return decodeURIComponent(s); } catch (e) { return s; } };
			this._l.push(i < 0 ? [d(p), ''] : [d(p.slice(0, i)), d(p.slice(i + 1))]); }
	}
	_new() { if (this._u) this._u._p.search = this._l.length ? '?' + this : ''; }
	get(k) { return this._l.find(x => x[0] === k)?.[1] ?? null; }
	getAll(k) { return this._l.filter(x => x[0] === k).map(x => x[1]); }
	has(k) { return this._l.some(x => x[0] === k); }
	set(k, v) { const i = this._l.findIndex(x => x[0] === k); if (i < 0) this._l.push([str(k), str(v)]); else { this._l[i][1] = str(v); const keep = this._l[i]; hide(this, '_l', this._l.filter(x => x[0] !== k || x === keep)); } this._new(); }
	append(k, v) { this._l.push([str(k), str(v)]); this._new(); }
	delete(k) { hide(this, '_l', this._l.filter(x => x[0] !== k)); this._new(); }
	sort() { this._l.sort((a, b) => a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0); this._new(); }
	forEach(f, t) { for (const [k, v] of this._l) f.call(t, v, k, this); }
	keys() { return this._l.map(x => x[0])[Symbol.iterator](); }
	values() { return this._l.map(x => x[1])[Symbol.iterator](); }
	entries() { return this._l.map(x => [...x])[Symbol.iterator](); }
	[Symbol.iterator]() { return this.entries(); }
	get size() { return this._l.length; }
	toString() { const e = s => encodeURIComponent(s).replace(/%20/g, '+').replace(/[!'()~]/g, c => '%' + c.charCodeAt(0).toString(16).toUpperCase()); return this._l.map(([k, v]) => e(k) + '=' + e(v)).join('&'); }
}
const PORTS = { 'http:': '80', 'https:': '443', 'ftp:': '21', 'ws:': '80', 'wss:': '443' };
function split(s, base) {
	s = str(s).trim().replace(/[\t\n\r]/g, '');
	let m = /^([a-z][a-z0-9+.-]*:)(.*)$/is.exec(s);
	const u = { protocol: '', username: '', password: '', hostname: '', port: '', pathname: '', search: '', hash: '' };
	const tail = r => { let i = r.indexOf('#'); if (i >= 0) { u.hash = r.length > i + 1 ? r.slice(i) : ''; r = r.slice(0, i); } i = r.indexOf('?'); if (i >= 0) { u.search = r.length > i + 1 ? r.slice(i) : ''; r = r.slice(0, i); } return r; };
	const dots = p => { const o = []; const l = p.split('/'); l.forEach((x, i) => { if (x === '..') { if (o.length > 1) o.pop(); if (i === l.length - 1) o.push(''); } else if (x === '.') { if (i === l.length - 1) o.push(''); } else o.push(x); }); return o.join('/').replace(/[ "<>`{}]/g, c => encodeURIComponent(c)); };
	const host = r => {
		const k = /^[^/?#\\]*/.exec(r)[0], at = k.lastIndexOf('@'); let h = k.slice(at + 1);
		if (at >= 0) [u.username, u.password = ''] = k.slice(0, at).split(/:(.*)/s);
		const p = /:(\d*)$/.exec(h); if (p) { h = h.slice(0, p.index); u.port = p[1] === PORTS[u.protocol] ? '' : p[1]; }
		u.hostname = h.toLowerCase(); u.pathname = dots(tail(r.slice(k.length)).replace(/\\/g, '/') || '/');
	};
	if (m && (!base || low(m[1]) in PORTS || m[2].startsWith('/') || !(low(m[1]) === base.protocol))) {
		u.protocol = low(m[1]);
		if (/^[/\\]{2}/.test(m[2])) host(m[2].slice(2));
		else if (u.protocol in PORTS) host(m[2].replace(/^\/+/, ''));
		else u.pathname = tail(m[2]);
		if (u.protocol in PORTS && !u.hostname) throw new TypeError('Invalid URL');
		return u;
	}
	if (!base) throw new TypeError('Invalid URL');
	Object.assign(u, base, { search: '', hash: '' });
	if (/^[/\\]{2}/.test(s)) { u.username = u.password = u.port = ''; host(s.slice(2)); return u; }
	const p = tail(s);
	if (p === '') { u.pathname = base.pathname; if (!u.search && !s.startsWith('?')) u.search = base.search; }
	else u.pathname = dots(p.startsWith('/') ? p : base.pathname.replace(/[^/]*$/, '') + p);
	return u;
}
class URL {
	constructor(s, b) { hide(this, '_p', split(s, b === undefined ? null : split(b))); }
	static canParse(s, b) { try { new URL(s, b); return true; } catch (e) { return false; } }
	static parse(s, b) { try { return new URL(s, b); } catch (e) { return null; } }
	static createObjectURL() { return 'blob:null'; } static revokeObjectURL() {}
	get href() { const p = this._p; return p.protocol + (p.hostname || p.protocol in PORTS || p.protocol === 'file:' ? '//' : '') + (p.username ? p.username + (p.password ? ':' + p.password : '') + '@' : '') + this.host + p.pathname + p.search + p.hash; }
	set href(v) { hide(this, '_p', split(v)); }
	get host() { return this._p.hostname + (this._p.port ? ':' + this._p.port : ''); }
	set host(v) { [this._p.hostname, this._p.port = ''] = str(v).split(':'); }
	get origin() { const p = this._p; return p.protocol in PORTS ? p.protocol + '//' + this.host : 'null'; }
	get searchParams() { if (!this._s) hide(this, '_s', new URLSearchParams(this._p.search)); hide(this._s, '_u', this); return this._s; }
	get search() { return this._p.search; }
	set search(v) { v = str(v); this._p.search = v && v !== '?' ? v.startsWith('?') ? v : '?' + v : ''; if (this._s) hide(this._s, '_l', new URLSearchParams(v)._l); }
	get hash() { return this._p.hash; }
	set hash(v) { v = str(v); this._p.hash = v && v !== '#' ? v.startsWith('#') ? v : '#' + v : ''; }
	get pathname() { return this._p.pathname; }
	set pathname(v) { this._p.pathname = str(v).startsWith('/') ? str(v) : '/' + v; }
	toString() { return this.href; } toJSON() { return this.href; }
}
for (const k of ['protocol', 'username', 'password', 'hostname', 'port']) def(URL.prototype, k, { configurable: true, get() { return this._p[k]; }, set(v) { this._p[k] = str(v); } });
let here = new URL(pageURL);
function absolute(s) { try { return new URL(s, document.baseURI).href; } catch (e) { return str(s); } }

// --- the document -----------------------------------------------------------------------------------------
class DocumentFragment extends Node { constructor() { super(); roomy(); hide(this, '_id', M.make()); nodes.set(this._id, this); } getElementById(i) { return node(M.find(this._id, 'i', str(i))[0]); } }
mix(DocumentFragment, Parent);
class ShadowRoot extends DocumentFragment {
	constructor() { throw new TypeError('Illegal constructor'); }
	get nodeType() { return 11; } get nodeName() { return '#document-fragment'; }
	get parentNode() { return null; } get parentElement() { return null; } get nextSibling() { return null; } get previousSibling() { return null; }
	get host() { return node(M.parent(this._id)); }
	get mode() { return M.get(this._id, 'shadowrootmode') ?? 'open'; }
	get delegatesFocus() { return false; } get slotAssignment() { return 'named'; } get clonable() { return false; } get serializable() { return false; }
	get activeElement() { return null; } get styleSheets() { return []; } get fullscreenElement() { return null; } get pointerLockElement() { return null; }
	elementFromPoint() { return null; } elementsFromPoint() { return []; } getSelection() { return null; } getAnimations() { return []; }
	get innerHTML() { return M.html(this._id, true); }
	set innerHTML(h) {
		const was = observers.size ? [...this.childNodes] : [];
		for (let i; (i = M.first(this._id));) M.remove(i);
		roomy();
		M.parse(this._id, h == null ? '' : str(h));
		markRun(this._id);
		changed(this, observers.size ? [...this.childNodes] : [], was);
		if (this.isConnected) for (const n of this.childNodes) meet(n);
	}
	get adoptedStyleSheets() { return this._as ?? []; }
	set adoptedStyleSheets(l) { adopt(this, l); }
}
// constructed sheets adopted by a document or a shadow root: each gets a <style> of its own (C reads it there)
function adopt(root, l) {
	const old = root._as ?? [];
	hide(root, '_as', [...l]);
	for (const sh of old) if (!root._as.includes(sh) && sh._els?.has(root)) { sh._els.get(root).remove(); sh._els.delete(root); }
	for (const sh of root._as) {
		if (!sh._els) hide(sh, '_els', new Map());
		if (sh._els.has(root)) continue;
		const e = document.createElement('style');
		e.textContent = sh._c;
		sh._els.set(root, e);
		if (root instanceof Document) (root.head ?? root.body ?? root).append(e); else root.prepend(e);
	}
}
// walking the tree, by the DOM standard's own words: 1 taken, 2 not with all in it, 3 not itself
function sift(w, n) {
	if (!(w.whatToShow >>> 0 & 1 << n.nodeType - 1)) return 3;
	return !w.filter ? 1 : +(typeof w.filter === 'function' ? w.filter(n) : w.filter.acceptNode(n));
}
class TreeWalker {
	constructor(root, what, filter) { this.root = this.currentNode = root; this.whatToShow = what ?? -1; this.filter = filter ?? null; }
	parentNode() {
		for (let n = this.currentNode; n && n !== this.root; ) { n = n.parentNode; if (n && sift(this, n) === 1) return this.currentNode = n; }
		return null;
	}
	_child(first, next) {
		let n = this.currentNode[first];
		while (n) {
			const r = sift(this, n);
			if (r === 1) return this.currentNode = n;
			if (r === 3 && n[first]) { n = n[first]; continue; }
			while (n) {
				if (n[next]) { n = n[next]; break; }
				const p = n.parentNode;
				if (!p || p === this.root || p === this.currentNode) return null;
				n = p;
			}
		}
		return null;
	}
	firstChild() { return this._child('firstChild', 'nextSibling'); }
	lastChild() { return this._child('lastChild', 'previousSibling'); }
	_sibling(first, next) {
		let n = this.currentNode;
		if (n === this.root) return null;
		for (;;) {
			let s = n[next];
			while (s) {
				n = s;
				const r = sift(this, n);
				if (r === 1) return this.currentNode = n;
				s = n[first];
				if (r === 2 || !s) s = n[next];
			}
			n = n.parentNode;
			if (!n || n === this.root || sift(this, n) === 1) return null;
		}
	}
	nextSibling() { return this._sibling('firstChild', 'nextSibling'); }
	previousSibling() { return this._sibling('lastChild', 'previousSibling'); }
	previousNode() {
		let n = this.currentNode;
		while (n !== this.root) {
			let s = n.previousSibling;
			while (s) {
				n = s;
				let r = sift(this, n);
				while (r !== 2 && n.lastChild) { n = n.lastChild; r = sift(this, n); }
				if (r === 1) return this.currentNode = n;
				s = n.previousSibling;
			}
			if (n === this.root || !n.parentNode) return null;
			n = n.parentNode;
			if (sift(this, n) === 1) return this.currentNode = n;
		}
		return null;
	}
	nextNode() {
		let n = this.currentNode, r = 1;
		for (;;) {
			while (r !== 2 && n.firstChild) { n = n.firstChild; r = sift(this, n); if (r === 1) return this.currentNode = n; }
			let t = n, s = null;
			while (t) { if (t === this.root) return null; if ((s = t.nextSibling)) break; t = t.parentNode; }
			if (!s) return null;
			n = s; r = sift(this, n);
			if (r === 1) return this.currentNode = n;
		}
	}
}
class NodeIterator {
	constructor(root, what, filter) { this.root = this.referenceNode = root; this.pointerBeforeReferenceNode = true; this.whatToShow = what ?? -1; this.filter = filter ?? null; }
	_go(next) {
		let n = this.referenceNode, before = this.pointerBeforeReferenceNode;
		for (;;) {
			if (next ? before : !before) before = !next;
			else if (next) {
				let t = n, s = n.firstChild;
				while (!s && t && t !== this.root) { s = t.nextSibling; t = t.parentNode; }
				if (!s) return null;
				n = s;
			} else {
				if (n === this.root) return null;
				let s = n.previousSibling;
				if (s) { while (s.lastChild) s = s.lastChild; n = s; } else n = n.parentNode;
				if (!n) return null;
			}
			if (sift(this, n) === 1) { this.referenceNode = n; this.pointerBeforeReferenceNode = before; return n; }
		}
	}
	nextNode() { return this._go(true); } previousNode() { return this._go(false); } detach() {}
}
class Document extends Node {
	get documentElement() { return this.firstElementChild; }
	get head() { return this.documentElement?.children.find(e => e.localName === 'head') ?? null; }
	get body() { return this.documentElement?.children.find(e => e.localName === 'body') ?? null; }
	get title() { return (this.querySelector('title')?.textContent ?? '').replace(/\s+/g, ' ').trim(); }
	set title(v) { let t = this.querySelector('title'); if (!t && this.head) t = this.head.appendChild(this.createElement('title')); if (t) t.textContent = v; M.title(str(v)); }
	get URL() { return here.href; } get documentURI() { return here.href; } get location() { return location; } set location(v) { location.href = v; }
	get baseURI() { const b = M.find(1, 't', 'base')[0], h = b && M.get(b, 'href'); return h ? new URL(h, here.href).href : here.href; }
	get domain() { return here.hostname; } set domain(v) {}
	get referrer() { return ''; } get characterSet() { return 'UTF-8'; } get charset() { return 'UTF-8'; } get contentType() { return 'text/html'; } get compatMode() { return 'CSS1Compat'; }
	get cookie() { return M.cookie(); } set cookie(v) { M.cookie(str(v)); }
	get defaultView() { return G; } get doctype() { return { name: 'html' }; } get implementation() { return { createHTMLDocument: () => { const f = new DocumentFragment(); f.body = f.appendChild(this.createElement('body')); f.createElement = n => this.createElement(n); return f; }, hasFeature: () => true }; }
	get activeElement() { return this._active && this._active.isConnected ? this._active : this.body; }
	get hidden() { return false; } get visibilityState() { return 'visible'; } hasFocus() { return true; }
	get forms() { const l = this.getElementsByTagName('form'); for (const f of l) for (const k of [f.name, f.id]) if (k && !(k in l)) hide(l, k, f); return l; } get images() { return this.getElementsByTagName('img'); } get links() { return this.querySelectorAll('a[href],area[href]'); } get scripts() { return this.getElementsByTagName('script'); } get anchors() { return this.querySelectorAll('a[name]'); }
	get styleSheets() { return []; } get adoptedStyleSheets() { return this._as ?? []; }
	set adoptedStyleSheets(l) { adopt(this, l); }
	get fonts() { return { ready: Promise.resolve(), load: () => Promise.resolve([]), addEventListener() {}, check: () => true, forEach() {} }; }
	get scrollingElement() { return this.documentElement; }
	getElementById(i) { return node(M.find(1, 'i', str(i))[0]); }
	getElementsByName(n) { return this.querySelectorAll('[name="' + str(n).replace(/["\\]/g, '\\$&') + '"]'); }
	createElement(n) { n = low(n); const C = custom.get(n); if (C) { try { const e = new C(); hide(e, '_up', true); return e; } catch (e) { report(e); } } return node(M.make(n)); }
	createElementNS(x, n) { return this.createElement(n); }
	createTextNode(s) { return new Text(s); }
	createComment() { return new Comment(); }
	createDocumentFragment() { return new DocumentFragment(); }
	createAttribute(n) { return { name: low(n), value: '' }; }
	createEvent() { return new CustomEvent(''); }
	createRange() { return { selectNodeContents() {}, setStart() {}, setEnd() {}, collapse() {}, getBoundingClientRect: () => new DOMRect(), getClientRects: () => [], createContextualFragment: h => fragment(h), commonAncestorContainer: document.body }; }
	createTreeWalker(root, what = -1, filter = null) { return new TreeWalker(root, what, filter); }
	createNodeIterator(root, what = -1, filter = null) { return new NodeIterator(root, what, filter); }
	importNode(n, deep) { return n.cloneNode(deep); } adoptNode(n) { n.remove?.(); return n; }
	elementFromPoint() { return this.body; } getSelection() { return G.getSelection(); } execCommand() { return false; } queryCommandSupported() { return false; }
	// (all scripts run when the page is read: what they write goes in after them)
	write(...a) { const h = a.join(''), s = this.currentScript; if (s && s.parentNode) { const f = new DocumentFragment(); M.parse(f._id, h, 'div'); const at = s._w && s._w.parentNode === s.parentNode ? s._w : s, last = f.lastChild; at.after(f); if (last) hide(s, '_w', last); } else if (this.body) { const f = new DocumentFragment(); M.parse(f._id, h, 'div'); this.body.appendChild(f); } }
	writeln(...a) { this.write(...a, '\n'); } open() { return this; } close() {}
}
mix(Document, Parent);
handlers(Document.prototype);
const document = node(1);
hide(document, '_active', null);
document.currentScript = null; document.readyState = 'loading';

// --- where the page is -------------------------------------------------------------------------------------------
const location = { assign: u => { location.href = u; }, replace: u => M.go(absolute(u), true), reload: () => M.go(here.href, true), toString: () => here.href, ancestorOrigins: [] };
for (const k of ['href', 'protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash', 'origin'])
	def(location, k, { enumerable: true, get: () => here[k], set(v) {
		const u = new URL(here.href); if (k === 'href') u.href = absolute(v); else u[k] = v;
		if (u.href.replace(/#.*/, '') === here.href.replace(/#.*/, '') && u.hash) { const was = here.href; here = u; M.go(u.href, false); const e = new Event('hashchange'); e.oldURL = was; e.newURL = u.href; setTimeout(() => fire(G, e), 0); }
		else M.go(u.href, false);
	} });
const past = [null]; let at = 0;
const history = { get length() { return past.length; }, get state() { return past[at]; }, scrollRestoration: 'auto',
	pushState(s, t, u) { past.length = at + 1; past.push(s); at++; if (u != null) here = new URL(u, here.href); }, replaceState(s, t, u) { past[at] = s; if (u != null) here = new URL(u, here.href); },
	go(n) { if (at + n >= 0 && at + n < past.length && n) { at += n; const e = new Event('popstate'); e.state = past[at]; setTimeout(() => fire(G, e), 0); } }, back() { this.go(-1); }, forward() { this.go(1); } };
class Storage { constructor() { hide(this, '_m', new Map()); } get length() { return this._m.size; } key(i) { return [...this._m.keys()][i] ?? null; } getItem(k) { return this._m.get(str(k)) ?? null; } setItem(k, v) { this._m.set(str(k), str(v)); } removeItem(k) { this._m.delete(str(k)); } clear() { this._m.clear(); } }
const storage = () => new Proxy(new Storage(), { get: (t, k) => k in t ? typeof t[k] === 'function' ? t[k].bind(t) : t[k] : t.getItem(k) ?? undefined, set(t, k, v) { t.setItem(k, v); return true; }, deleteProperty(t, k) { t.removeItem(k); return true; }, has: (t, k) => k in t || t._m.has(k), ownKeys: t => [...t._m.keys()], getOwnPropertyDescriptor: (t, k) => t._m.has(k) ? { value: t._m.get(k), writable: true, enumerable: true, configurable: true } : undefined });

// --- timers ------------------------------------------------------------------------------------------------------------
let timers = [], lastTimer = 0;
function plan(f, ms, every, a) {
	ms = Math.max(+ms || 0, 0);
	const t = { id: ++lastTimer, f, at: M.now() + ms, every: every ? Math.max(ms, 50) : 0, a };
	timers.push(t);
	return t.id;
}
const setTimeout = (f, ms, ...a) => plan(f, ms, false, a), clear = id => { timers = timers.filter(t => t.id !== id); };
function due() {
	const now = M.now(), l = timers.filter(t => t.at <= now).sort((a, b) => a.at - b.at || a.id - b.id);
	for (const t of l) {
		if (!timers.includes(t)) continue;		// (cleared by one before it)
		if (t.every) t.at = M.now() + t.every; else timers = timers.filter(x => x !== t);
		try { typeof t.f === 'function' ? t.f.apply(G, t.a) : (0, eval)(str(t.f)); } catch (e) { report(e); }
	}
	return nextTimer();
}
const nextTimer = () => timers.length ? Math.max(0, Math.min(...timers.map(t => t.at)) - M.now()) : -1;	// ms to the nearest, -1 none

// --- the network -----------------------------------------------------------------------------------------------------------
const asked = new Map(); let lastAsk = 0;
class Headers {
	constructor(h) { hide(this, '_m', new Map()); if (h) for (const [k, v] of h[Symbol.iterator] ? h : h instanceof Headers ? h.entries() : Object.entries(h)) this.append(k, v); }
	get(k) { return this._m.get(low(k)) ?? null; } set(k, v) { this._m.set(low(k), str(v)); } has(k) { return this._m.has(low(k)); } delete(k) { this._m.delete(low(k)); }
	append(k, v) { const o = this.get(k); this.set(k, o === null ? v : o + ', ' + v); }
	forEach(f, t) { for (const [k, v] of this._m) f.call(t, v, k, this); } entries() { return this._m.entries(); } keys() { return this._m.keys(); } values() { return this._m.values(); } [Symbol.iterator]() { return this._m.entries(); }
}
const headersOf = s => { const h = new Headers(); for (const l of s.split('\n')) { const i = l.indexOf(':'); if (i > 0) h.append(l.slice(0, i).trim(), l.slice(i + 1).trim()); } return h; };
class FormData {
	constructor(f) { hide(this, '_l', []); if (f) for (const e of f.elements) { if (!e.name || e.disabled || e.localName === 'button' || /^(submit|button|image|reset|file)$/.test(e.type) || (/^(checkbox|radio)$/.test(e.type) && !e.checked)) continue; this._l.push([e.name, /^(checkbox|radio)$/.test(e.type) ? e.getAttribute('value') ?? 'on' : e.value]); } }
	append(k, v) { this._l.push([str(k), str(v)]); } set(k, v) { this.delete(k); this.append(k, v); } get(k) { return this._l.find(x => x[0] === k)?.[1] ?? null; } getAll(k) { return this._l.filter(x => x[0] === k).map(x => x[1]); } has(k) { return this._l.some(x => x[0] === k); } delete(k) { hide(this, '_l', this._l.filter(x => x[0] !== k)); }
	forEach(f, t) { for (const [k, v] of this._l) f.call(t, v, k, this); } entries() { return this._l.map(x => [...x])[Symbol.iterator](); } keys() { return this._l.map(x => x[0])[Symbol.iterator](); } values() { return this._l.map(x => x[1])[Symbol.iterator](); } [Symbol.iterator]() { return this.entries(); }
}
function ask(method, url, headers, body, done) {
	const id = ++lastAsk, h = new Headers(headers);
	if (body instanceof URLSearchParams || body instanceof FormData) { if (!h.has('content-type')) h.set('content-type', 'application/x-www-form-urlencoded;charset=UTF-8'); body = new URLSearchParams([...body]).toString(); }
	else if (body != null && typeof body !== 'string') body = str(body);
	if (body != null && !h.has('content-type')) h.set('content-type', 'text/plain;charset=UTF-8');
	asked.set(id, done);
	if (!M.request(id, method.toUpperCase(), absolute(url), [...h].map(([k, v]) => k + ': ' + v + '\r\n').join(''), body ?? null))
		setTimeout(() => answer(id, 0, '', '', ''), 0);
	return id;
}
function answer(id, ...a) { const f = asked.get(id); asked.delete(id); if (f) try { f(...a); } catch (e) { report(e); } }
class Response {
	constructor(b, o = {}) { hide(this, '_b', b == null ? '' : str(b)); this.status = o.status ?? 200; this.statusText = o.statusText ?? ''; this.ok = this.status >= 200 && this.status < 300; this.headers = o.headers instanceof Headers ? o.headers : new Headers(o.headers); this.url = o.url ?? ''; this.redirected = false; this.type = 'basic'; this.bodyUsed = false; }
	text() { this.bodyUsed = true; return Promise.resolve(this._b); } json() { return this.text().then(JSON.parse); } arrayBuffer() { return this.text().then(s => new TextEncoder().encode(s).buffer); } clone() { return new Response(this._b, this); }
	blob() { return this.text().then(s => ({ size: s.length, type: this.headers.get('content-type') ?? '', text: () => Promise.resolve(s) })); }
	get body() { if (this._s === undefined) hide(this, '_s', this._b === '' ? null : new ReadableStream({ start: c => { c.enqueue(new TextEncoder().encode(this._b)); c.close(); } })); return this._s; }
}
// a stream of chunks, enough for a reader loop and for `instanceof` checks; a fetch answer arrives whole, so its stream is one chunk
class ReadableStream {
	constructor(src = {}) {
		hide(this, '_q', []); hide(this, '_src', src); hide(this, '_done', false); hide(this, '_err', undefined); hide(this, '_locked', false);
		const c = { enqueue: x => { this._q.push(x); }, close: () => { this._done = true; }, error: e => { this._err = e; this._done = true; }, desiredSize: 1 };
		hide(this, '_c', c);
		if (src.start) try { const r = src.start(c); if (r && r.then) r.then(null, c.error); } catch (e) { c.error(e); }
	}
	get locked() { return this._locked; }
	async _read() {
		if (!this._q.length && !this._done && this._src.pull) await this._src.pull(this._c);
		if (this._q.length) return { value: this._q.shift(), done: false };
		if (this._err !== undefined) throw this._err;
		return { value: undefined, done: true };
	}
	getReader() {
		if (this._locked) throw new TypeError('ReadableStream is locked');
		this._locked = true;
		return { read: () => this._read(), releaseLock: () => { this._locked = false; }, cancel: r => this.cancel(r), closed: Promise.resolve() };
	}
	cancel(r) { this._done = true; this._q.length = 0; try { this._src.cancel?.(r); } catch (e) {} return Promise.resolve(); }
	tee() { return [this, this]; }
	async pipeTo(w) { const rd = this.getReader(), wr = w.getWriter?.(); for (;;) { const { value, done } = await rd.read(); if (done) break; await wr?.write(value); } await wr?.close?.(); }
	pipeThrough(t) { this.pipeTo(t.writable); return t.readable; }
	[Symbol.asyncIterator]() { const rd = this.getReader(); return { next: () => rd.read(), return: () => { rd.releaseLock(); return Promise.resolve({ value: undefined, done: true }); } }; }
}
class WritableStream {
	constructor(sink = {}) { hide(this, '_s', sink); hide(this, '_locked', false); if (sink.start) sink.start({}); }
	get locked() { return this._locked; }
	getWriter() { this._locked = true; const s = this._s; return { write: x => Promise.resolve(s.write?.(x)), close: () => Promise.resolve(s.close?.()), abort: r => Promise.resolve(s.abort?.(r)), releaseLock: () => { this._locked = false; }, ready: Promise.resolve(), closed: Promise.resolve() }; }
	abort(r) { return Promise.resolve(this._s.abort?.(r)); } close() { return Promise.resolve(this._s.close?.()); }
}
class TransformStream {
	constructor(t = {}) {
		this.readable = new ReadableStream({});
		const out = { enqueue: x => this.readable._c.enqueue(x), error: e => this.readable._c.error(e), terminate: () => this.readable._c.close() };
		this.writable = new WritableStream({ write: x => t.transform ? t.transform(x, out) : out.enqueue(x), close: () => { if (t.flush) t.flush(out); this.readable._c.close(); } });
		if (t.start) t.start(out);
	}
}
class Request { constructor(u, o = {}) { this.url = u instanceof Request ? u.url : absolute(u); this.method = (o.method ?? u.method ?? 'GET').toUpperCase(); this.headers = new Headers(o.headers ?? u.headers); this.body = o.body ?? u.body ?? null; this.signal = o.signal ?? null; this.credentials = o.credentials ?? 'same-origin'; } clone() { return new Request(this); } }
const fetch = (u, o) => new Promise((ok, no) => {
	const r = new Request(u, o);
	if (r.signal?.aborted) return no(new DOMException('aborted', 'AbortError'));
	r.signal?.addEventListener('abort', () => no(new DOMException('aborted', 'AbortError')));
	ask(r.method, r.url, r.headers, r.body, (status, url, h, b) => status ? ok(new Response(b, { status, url, headers: headersOf(h) })) : no(new TypeError('Failed to fetch')));
});
class XMLHttpRequest extends EventTarget {
	constructor() { super(); this.readyState = 0; this.status = 0; this.statusText = ''; this.responseText = ''; this.responseType = ''; this.responseURL = ''; this.timeout = 0; this.withCredentials = false; hide(this, '_h', new Headers()); hide(this, '_n', 0); hide(this, '_up', new EventTarget()); }
	get upload() { return this._up; }
	open(m, u) { this._m = str(m); this._url = str(u); this._state(1); }
	setRequestHeader(k, v) { this._h.append(k, v); } overrideMimeType() {}
	getResponseHeader(k) { return this._rh ? this._rh.get(k) : null; } getAllResponseHeaders() { return this._rh ? [...this._rh].map(([k, v]) => k + ': ' + v + '\r\n').join('') : ''; }
	get response() { if (this.responseType === 'json') try { return JSON.parse(this.responseText); } catch (e) { return null; } return this.responseText; } get responseXML() { return null; }
	_state(n) { this.readyState = n; fire(this, new Event('readystatechange')); }
	send(b) { const n = this._n = ask(this._m, this._url, this._h, b, (status, url, h, body) => { if (n !== this._n) return; this.status = status; this.responseURL = url; this._rh = headersOf(h); if (status) { this._state(2); this.responseText = body; this._state(3); } this._state(4); const e = t => { const x = new Event(t); x.loaded = x.total = body.length; x.lengthComputable = true; fire(this, x); }; e(status ? 'load' : 'error'); e('loadend'); }); }
	abort() { this._n = 0; this.readyState = 0; fire(this, new Event('abort')); }
}
handlers(XMLHttpRequest.prototype, ['readystatechange', 'load', 'error', 'abort', 'timeout', 'progress', 'loadend', 'loadstart']);
['UNSENT', 'OPENED', 'HEADERS_RECEIVED', 'LOADING', 'DONE'].forEach((k, i) => { XMLHttpRequest[k] = XMLHttpRequest.prototype[k] = i; });
class AbortSignal extends EventTarget { constructor() { super(); this.aborted = false; this.reason = undefined; } throwIfAborted() { if (this.aborted) throw this.reason; } static timeout(ms) { const c = new AbortController(); setTimeout(() => c.abort(), ms); return c.signal; } }
handlers(AbortSignal.prototype, ['abort']);
class AbortController { constructor() { this.signal = new AbortSignal(); } abort(r = new DOMException('aborted', 'AbortError')) { if (this.signal.aborted) return; this.signal.aborted = true; this.signal.reason = r; fire(this.signal, new Event('abort')); } }
// --- WebSocket: the browser holds the connection (net/ws.c); M.wsOpen/wsSend/wsClose go out, wsOpened/wsMessage/wsClosed come back --------------
const sockets = new Map(); let lastSock = 0;
class WebSocket extends EventTarget {
	constructor(url, protocols = []) {
		super();
		let u = absolute(url);
		if (/^https?:/i.test(u)) u = u.replace(/^http/i, 'ws');
		if (!/^wss?:\/\//i.test(u)) throw new DOMException('not a WebSocket URL: ' + u, 'SyntaxError');
		if (u.includes('#')) throw new DOMException('a fragment in a WebSocket URL', 'SyntaxError');
		const list = typeof protocols === 'string' ? [protocols] : [...protocols].map(str);
		if (new Set(list).size !== list.length || list.some(p => !/^[!#$%&'*+\-.^_`|~0-9A-Za-z]+$/.test(p))) throw new DOMException('bad subprotocol', 'SyntaxError');
		this.url = u; this.readyState = 0; this.protocol = ''; this.extensions = ''; this.bufferedAmount = 0; this.binaryType = 'blob';
		hide(this, '_id', ++lastSock);
		sockets.set(this._id, this);
		if (!M.wsOpen(this._id, u, list.join(', '))) setTimeout(() => wsClosed(this._id, 1006, 'refused'), 0);
	}
	send(d) {
		if (this.readyState === 0) throw new DOMException('still connecting', 'InvalidStateError');
		if (this.readyState !== 1) return;
		if (d instanceof Blob) M.wsSend(this._id, 1, d._u.slice().buffer);
		else if (d instanceof ArrayBuffer) M.wsSend(this._id, 1, d);
		else if (ArrayBuffer.isView(d)) M.wsSend(this._id, 1, d.buffer.slice(d.byteOffset, d.byteOffset + d.byteLength));
		else M.wsSend(this._id, 0, str(d));
	}
	close(code, reason) {
		if (code !== undefined && code !== 1000 && !(code >= 3000 && code <= 4999)) throw new DOMException('a close code is 1000 or 3000 to 4999', 'InvalidAccessError');
		reason = reason === undefined ? '' : str(reason);
		if (new TextEncoder().encode(reason).length > 123) throw new DOMException('a close reason is 123 bytes at most', 'SyntaxError');
		if (this.readyState >= 2) return;
		this.readyState = 2;
		M.wsClose(this._id, code ?? 0, reason);
	}
}
handlers(WebSocket.prototype, ['open', 'message', 'error', 'close']);
['CONNECTING', 'OPEN', 'CLOSING', 'CLOSED'].forEach((k, i) => { WebSocket[k] = WebSocket.prototype[k] = i; });
function wsOpened(id, protocol) { const s = sockets.get(id); if (!s || s.readyState !== 0) return; s.readyState = 1; s.protocol = protocol; fire(s, new Event('open')); }
function wsMessage(id, data) {
	const s = sockets.get(id); if (!s || s.readyState !== 1) return;
	if (data instanceof ArrayBuffer && s.binaryType !== 'arraybuffer') data = new Blob([data]);
	const e = new MessageEvent('message', { data }); e.origin = s.url.replace(/^(wss?:\/\/[^\/?#]*).*$/, '$1'); e.isTrusted = true;
	fire(s, e);
}
function wsClosed(id, code, reason) {
	const s = sockets.get(id); if (!s) return;
	sockets.delete(id);
	const was = s.readyState; s.readyState = 3;
	if (was === 0 || code === 1006) fire(s, new Event('error'));
	fire(s, new CloseEvent('close', { wasClean: code !== 1006, code, reason }));
}

// --- odds and ends -------------------------------------------------------------------------------------------------------------
class TextEncoder { get encoding() { return 'utf-8'; } encode(s = '') { const u = unescape(encodeURIComponent(str(s).toWellFormed())), a = new Uint8Array(u.length); for (let i = 0; i < u.length; i++) a[i] = u.charCodeAt(i); return a; } }
class TextDecoder { get encoding() { return 'utf-8'; } decode(b) { const a = b ? new Uint8Array(b.buffer ?? b, b.byteOffset ?? 0, b.byteLength) : []; let s = ''; for (let i = 0; i < a.length;) { const c = a[i++], n = c < 0x80 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3; let v = n ? c & 0x3F >> n : c; for (let k = 0; k < n; k++) v = v << 6 | (a[i++] ?? 0) & 0x3F; s += v < 0x110000 ? String.fromCodePoint(v) : '\ufffd'; } return s; } }
const B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
const btoa = s => { s = str(s); let r = ''; for (let i = 0; i < s.length; i += 3) { const [a, b, c] = [0, 1, 2].map(k => s.charCodeAt(i + k)); if (a > 255 || b > 255 || c > 255) throw new DOMException('not Latin-1', 'InvalidCharacterError'); r += B64[a >> 2] + B64[(a & 3) << 4 | b >> 4] + (i + 1 < s.length ? B64[(b & 15) << 2 | c >> 6] : '=') + (i + 2 < s.length ? B64[c & 63] : '='); } return r; };
const atob = s => { s = str(s).replace(/[\s=]/g, ''); let r = '', v = 0, n = 0; for (const c of s) { const k = B64.indexOf(c); if (k < 0) throw new DOMException('not base64', 'InvalidCharacterError'); v = v << 6 | k; if ((n += 6) >= 8) r += String.fromCharCode(v >> (n -= 8) & 255); v &= 0xFFFF; } return r; };
function copyOf(v, seen = new Map()) {
	if (typeof v !== 'object' || v === null) { if (typeof v === 'function') throw new DOMException('a function', 'DataCloneError'); return v; }
	if (seen.has(v)) return seen.get(v);
	if (v instanceof Date) return new Date(+v);
	const r = Array.isArray(v) ? [] : v instanceof Map ? new Map() : v instanceof Set ? new Set() : {}; seen.set(v, r);
	if (v instanceof Map) for (const [k, x] of v) r.set(copyOf(k, seen), copyOf(x, seen)); else if (v instanceof Set) for (const x of v) r.add(copyOf(x, seen)); else for (const k of Object.keys(v)) r[k] = copyOf(v[k], seen);
	return r;
}
const media = q => {
	const w = M.window()[0], one = p => p.split(/\s+and\s+/i).every(t => {
		let not = false; t = low(t).trim().replace(/^only\s+/, '').replace(/^not\s+/, () => { not = true; return ''; });
		const m = /^\(\s*([\w-]+)\s*(?::\s*([^)]+))?\)$/.exec(t), px = s => /em$/.test(s) ? parseFloat(s) * 16 : parseFloat(s);
		const r = !m ? t === 'screen' || t === 'all' || t === '' : m[1] === 'min-width' ? w >= px(m[2]) : m[1] === 'max-width' ? w <= px(m[2]) : m[1] === 'prefers-color-scheme' ? m[2].trim() === 'light'
			: m[1] === 'prefers-reduced-motion' ? m[2] === undefined || m[2].trim() === 'reduce' : m[1] === 'orientation' ? m[2].trim() === 'landscape' : /^(any-)?hover$/.test(m[1]) ? m[2]?.trim() !== 'none' : /^(any-)?pointer$/.test(m[1]) ? m[2]?.trim() === 'fine' : false;
		return r !== not;
	});
	const t = new EventTarget(); t.media = str(q); t.matches = str(q).split(',').some(one); t.onchange = null; t.addListener = t.removeListener = () => {}; return t;
};
function computed(e) {				// (little is told: what is written on it, and whether it shows)
	return new Proxy({}, { get(t, k) {
		if (typeof k === 'symbol') return undefined;
		if (k === 'getPropertyValue') return p => (e.style.getPropertyValue(p) || usual(e, p));
		return e.style.getPropertyValue(dash(k)) || usual(e, dash(k));
	} });
}
function usual(e, p) {
	switch (p) {
	case 'display': return !M.box(e._id) && e.isConnected && e !== document.body && e !== document.documentElement ? 'none' : /^(a|span|b|i|em|strong|img|input|label|button|select|small|code|svg)$/.test(e.localName) ? 'inline' : 'block';
	case 'visibility': return 'visible'; case 'opacity': return '1'; case 'position': return 'static'; case 'float': return 'none';
	case 'width': return e.getBoundingClientRect().width + 'px'; case 'height': return e.getBoundingClientRect().height + 'px'; case 'font-size': return '16px'; case 'direction': return 'ltr'; case 'overflow': return 'visible';
	case 'transition-duration': case 'animation-duration': return '0s';
	default: return /^(margin|padding|border).*(top|right|bottom|left|width)$/.test(p) ? '0px' : '';
	}
}
const quiet = () => {}, console = { log, info: log, warn: log, error: log, debug: quiet, trace: quiet, dir: log, table: log, group: log, groupCollapsed: log, groupEnd: quiet, time: quiet, timeEnd: quiet, timeLog: quiet, count: quiet, clear: quiet, assert(c, ...a) { if (!c) log('Assertion failed:', ...a); } };
const agent = 'Mozilla/5.0 (X11; Manx) Manx/1.0';
const navigator = { userAgent: agent, appVersion: '5.0', appName: 'Netscape', appCodeName: 'Mozilla', product: 'Gecko', platform: 'Manx', vendor: '', language: 'en-US', languages: ['en-US', 'en'], onLine: true, cookieEnabled: true, doNotTrack: '1', globalPrivacyControl: true, hardwareConcurrency: 1, maxTouchPoints: 0, plugins: [], mimeTypes: [], webdriver: false,
	javaEnabled: () => false, sendBeacon: () => true, clipboard: { writeText: () => Promise.reject(new DOMException('no', 'NotAllowedError')) }, permissions: { query: () => Promise.resolve({ state: 'denied', addEventListener: quiet }) }, mediaDevices: {} };
const mark = [];
const performance = { now: () => M.now(), timeOrigin: Date.now() - M.now(), mark: n => { const e = { name: n, startTime: M.now(), entryType: 'mark', duration: 0 }; mark.push(e); return e; }, measure: n => ({ name: n, startTime: 0, duration: 0 }), clearMarks: quiet, clearMeasures: quiet, getEntries: () => [], getEntriesByName: n => mark.filter(e => e.name === n), getEntriesByType: () => [], timing: { navigationStart: Date.now() }, navigation: { type: 0 }, setResourceTimingBufferSize: quiet, toJSON: () => ({}) };
const crypto = { getRandomValues(a) { const b = new Uint8Array(a.buffer, a.byteOffset, a.byteLength); for (let i = 0; i < b.length; i++) b[i] = M.random() & 255; return a; }, randomUUID() { const h = [...this.getRandomValues(new Uint8Array(16))].map((x, i) => (i === 6 ? x & 15 | 64 : i === 8 ? x & 63 | 128 : x).toString(16).padStart(2, '0')).join(''); return h.replace(/^(.{8})(.{4})(.{4})(.{4})(.{12})$/, '$1-$2-$3-$4-$5'); } };

// a click made by a script, or by the browser: what the element does, unless told not to
function act(e) {
	const box = e.localName === 'input' && (e.type === 'checkbox' || e.type === 'radio'), was = box && e.checked;
	if (e.disabled) return true;
	if (box) e.checked = e.type === 'radio' ? true : !was;
	if (fire(e, new PointerEvent('click', { bubbles: true, cancelable: true, composed: true }))) { if (box) e.checked = was; return true; }
	if (box) { fire(e, new Event('input', { bubbles: true })); fire(e, new Event('change', { bubbles: true })); return true; }
	const a = e.closest('a[href]'), sm = !a && e.closest('summary');
	if (sm && sm.parentNode && sm.parentNode.localName === 'details' && !e.closest('button')) { const d = sm.parentNode; d.toggleAttribute('open'); setTimeout(() => fire(d, new Event('toggle'))); }
	else if (a) { if (a.getAttribute('href').startsWith('javascript:')) try { (0, eval)(decodeURIComponent(a.getAttribute('href').slice(11))); } catch (x) { report(x); } else location.href = a.href; }
	else if ((e.localName === 'button' || e.localName === 'input') && e.type === 'submit' && e.form) e.form.requestSubmit();
	else if (e.type === 'reset' && e.form) e.form.reset();
	else { const l = e.closest('label'); if (l && l.control && l.control !== e && !l.control.contains(e)) act(l.control); }
	return false;
}

// --- the window ---------------------------------------------------------------------------------------------------------------------
Object.setPrototypeOf(G, EventTarget.prototype);
const Audio = function (src) { const a = document.createElement('audio'); if (src) a.src = src; return a; }, Image = function (w, h) { const i = document.createElement('img'); if (w) i.width = w; if (h) i.height = h; return i; }, Option = function (t, v, d, s) { const o = document.createElement('option'); if (t) o.text = t; if (v !== undefined) o.value = v; if (s) o.selected = true; return o; };
// bytes, as a list of what they are made of
class Blob {
	constructor(parts = [], o = {}) {
		const l = [];
		for (const x of parts) l.push(x instanceof Blob ? x._u : x instanceof ArrayBuffer ? new Uint8Array(x)
			: ArrayBuffer.isView(x) ? new Uint8Array(x.buffer, x.byteOffset, x.byteLength) : new TextEncoder().encode(str(x)));
		const u = new Uint8Array(l.reduce((n, a) => n + a.length, 0));
		let at = 0;
		for (const a of l) { u.set(a, at); at += a.length; }
		hide(this, '_u', u);
		hide(this, '_t', str(o.type ?? '').toLowerCase());
	}
	get size() { return this._u.length; }
	get type() { return this._t; }
	slice(a, b, type) { return new Blob([this._u.slice(a, b)], { type }); }
	text() { return Promise.resolve(new TextDecoder().decode(this._u)); }
	arrayBuffer() { return Promise.resolve(this._u.slice().buffer); }
	bytes() { return Promise.resolve(this._u.slice()); }
}
class File extends Blob { constructor(parts, name, o = {}) { super(parts, o); this.name = str(name); this.lastModified = o.lastModified ?? Date.now(); } }
class FileReader extends EventTarget {
	constructor() { super(); this.readyState = 0; this.result = this.error = null; }
	_read(b, f) { this.readyState = 1; setTimeout(() => { this.result = f(b._u); this.readyState = 2; for (const t of ['load', 'loadend']) { const e = new Event(t); fire(this, e); } }, 0); }
	readAsText(b) { this._read(b, u => new TextDecoder().decode(u)); }
	readAsArrayBuffer(b) { this._read(b, u => u.slice().buffer); }
	readAsDataURL(b) { this._read(b, u => { let t = ''; for (const c of u) t += String.fromCharCode(c); return `data:${b.type || 'application/octet-stream'};base64,${btoa(t)}`; }); }
	abort() {}
}
handlers(FileReader.prototype);
// HTML by itself, as a page of its own (enough of one)
class DOMParser {
	parseFromString(h, type) {
		const b = document.createElement('body'), t = /<title[^>]*>([^<]*)/i.exec(h = str(h));
		M.parse(b._id, h, 'div'); markRun(b._id);
		const d = { nodeType: 9, body: b, documentElement: b, head: document.createElement('head'), title: t ? t[1] : '', contentType: str(type) };
		for (const k of ['querySelector', 'querySelectorAll', 'getElementsByTagName', 'getElementsByClassName']) d[k] = (...a) => b[k](...a);
		for (const k of ['createElement', 'createTextNode', 'createDocumentFragment', 'importNode', 'createElementNS', 'createTreeWalker']) if (document[k]) d[k] = (...a) => document[k](...a);
		d.getElementById = i => node(M.find(b._id, 'i', str(i))[0]) ?? null;
		for (const k of ['childNodes', 'children', 'firstChild', 'firstElementChild']) def(d, k, { get: () => b[k] });
		return d;
	}
}
class XMLSerializer { serializeToString(n) { return n.outerHTML ?? n.documentElement?.outerHTML ?? n.textContent; } }
class CSSStyleSheet {
	constructor(o = {}) { this.cssRules = []; this.media = o.media ?? ''; this.disabled = false; hide(this, '_c', ''); }
	replaceSync(s) { this._c = str(s); if (this._els) for (const e of this._els.values()) e.textContent = this._c; }
	replace(s) { this.replaceSync(s); return Promise.resolve(this); }
	insertRule(r) { this.replaceSync(this._c + '\n' + r); return 0; } deleteRule() {} addRule() { return -1; } removeRule() {}
}

// --- dates and numbers as people write them: English, whatever is asked for ------------------------------
const pad = (n, k = 2) => String(n).padStart(k, '0');
const MONTHS = ['January', 'February', 'March', 'April', 'May', 'June', 'July', 'August', 'September', 'October', 'November', 'December'];
const DAYS = ['Sunday', 'Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday', 'Saturday'];
const group = s => s.replace(/\B(?=(\d{3})+(?!\d))/g, ',');
class Formatter {
	constructor(l, o = {}) { hide(this, '_o', { ...o }); const f = this.format.bind(this); hide(this, 'format', f); }
	resolvedOptions() { return { locale: 'en-US', numberingSystem: 'latn', calendar: 'gregory', timeZone: 'UTC', ...this._o }; }
	formatToParts(...a) { return [{ type: 'literal', value: this.format(...a) }]; }
	static supportedLocalesOf(l) { return [].concat(l ?? []).filter(x => /^en\b/i.test(x)); }
}
class NumberFormat extends Formatter {
	format(v) {
		const o = this._o;
		let n = Number(v), end = '', min = o.minimumFractionDigits ?? (o.style === 'currency' ? 2 : 0), max = o.maximumFractionDigits ?? Math.max(min, o.style === 'currency' ? 2 : o.style === 'percent' ? 0 : 3);
		if (Number.isNaN(n)) return 'NaN';
		if (!Number.isFinite(n)) return n < 0 ? '-∞' : '∞';
		if (o.style === 'percent') { n *= 100; end = '%'; }
		if (o.notation === 'compact') {
			const i = Math.min(4, Math.floor(Math.log10(Math.max(1, Math.abs(n))) / 3));
			n /= 1000 ** i; end = ['', 'K', 'M', 'B', 'T'][i];
			if (o.maximumFractionDigits === undefined) max = Math.abs(n) < 100 && i ? 1 : 0;
		}
		let s = o.maximumSignificantDigits && n ? String(Number(Math.abs(n).toPrecision(o.maximumSignificantDigits))) : Math.abs(n).toFixed(Math.min(20, max));
		if (s.includes('.')) while (s.endsWith('0') && s.length - s.indexOf('.') - 1 > min) s = s.slice(0, -1);
		s = s.replace(/\.$/, '');
		let [w, f] = s.split('.');
		w = w.padStart(o.minimumIntegerDigits ?? 1, '0');
		if (o.useGrouping !== false) w = group(w);
		s = w + (f ? '.' + f : '') + end;
		if (o.style === 'currency') s = ({ USD: '$', EUR: '€', GBP: '£', JPY: '¥' }[o.currency] ?? o.currency + ' ') + s;
		if (o.style === 'unit') s += ' ' + o.unit;
		return (n < 0 && /[1-9]/.test(s) ? '-' : '') + s;
	}
}
class DateTimeFormat extends Formatter {
	format(v) {
		const o = { ...this._o }, d = v === undefined ? new Date() : new Date(v), utc = /^(utc|gmt)$/i.test(o.timeZone ?? '');
		if (Number.isNaN(+d)) throw new RangeError('Invalid time value');
		const g = k => d[(utc ? 'getUTC' : 'get') + k](), long = { full: 'long', long: 'long', medium: 'short' };
		if (o.dateStyle) { o.year = 'numeric'; o.day = 'numeric'; o.month = long[o.dateStyle] ?? 'numeric'; if (o.dateStyle === 'full') o.weekday = 'long'; if (o.dateStyle === 'short') o.year = '2-digit'; }
		if (o.timeStyle) { o.hour = 'numeric'; o.minute = '2-digit'; if (o.timeStyle !== 'short') o.second = '2-digit'; }
		if (!['weekday', 'year', 'month', 'day', 'hour', 'minute', 'second'].some(k => o[k])) o.year = o.month = o.day = 'numeric';
		const num = (n, how) => how === '2-digit' ? pad(n % 100) : String(n), cut = (s, how) => how === 'long' ? s : how === 'narrow' ? s[0] : s.slice(0, 3);
		const word = o.month && !/numeric|2-digit/.test(o.month), day = o.day && num(g('Date'), o.day), year = o.year && num(g('FullYear'), o.year);
		let s = word ? [cut(MONTHS[g('Month')], o.month), day].filter(Boolean).join(' ') + (year ? (day ? ', ' : ' ') + year : '')
			: [o.month && num(g('Month') + 1, o.month), day, year].filter(Boolean).join('/');
		if (o.weekday) s = cut(DAYS[g('Day')], o.weekday) + (s ? ', ' + s : '');
		if (o.hour || o.minute || o.second) {
			const h = g('Hours'), h24 = o.hour12 === false || /^h2/.test(o.hourCycle ?? '');
			let t = [o.hour && (h24 ? pad(h) : num(h % 12 || 12, o.hour)), o.minute && (o.hour || o.second ? pad(g('Minutes')) : String(g('Minutes'))), o.second && pad(g('Seconds'))].filter(Boolean).join(':');
			if (o.hour && !h24) t += h < 12 ? ' AM' : ' PM';
			s += (s ? o.dateStyle === 'full' || o.dateStyle === 'long' ? ' at ' : ', ' : '') + t;
		}
		return s + (o.timeZoneName && utc ? ' UTC' : '');
	}
	formatRange(a, b) { return `${this.format(a)} – ${this.format(b)}`; }
}
class PluralRules extends Formatter {
	format(n) { return this.select(n); }
	select(n) {
		n = Number(n);
		if (this._o.type !== 'ordinal') return n === 1 ? 'one' : 'other';
		const a = n % 10, b = n % 100;
		return a === 1 && b !== 11 ? 'one' : a === 2 && b !== 12 ? 'two' : a === 3 && b !== 13 ? 'few' : 'other';
	}
}
class RelativeTimeFormat extends Formatter {
	format(v, unit) {
		const u = str(unit).replace(/s$/, ''), n = Math.abs(v), past = v < 0 || Object.is(v, -0);
		if (this._o.numeric === 'auto') {
			if (u === 'day' && n <= 1) return v === 0 ? 'today' : past ? 'yesterday' : 'tomorrow';
			if (n <= 1 && /^(week|month|year|quarter)$/.test(u)) return (v === 0 ? 'this ' : past ? 'last ' : 'next ') + u;
			if (v === 0) return u === 'second' ? 'now' : 'this ' + u;
		}
		const w = this._o.style && this._o.style !== 'long' ? { second: 'sec.', minute: 'min.', hour: 'hr.', day: n === 1 ? 'day' : 'days', week: 'wk.', month: 'mo.', quarter: n === 1 ? 'qtr.' : 'qtrs.', year: 'yr.' }[u] : u + (n === 1 ? '' : 's');
		return past ? `${group(str(n))} ${w} ago` : `in ${group(str(n))} ${w}`;
	}
}
class ListFormat extends Formatter {
	format(l) { l = [...l]; const w = this._o.type === 'disjunction' ? 'or' : 'and'; return l.length < 2 ? l.join('') : l.length === 2 ? l.join(` ${w} `) : `${l.slice(0, -1).join(', ')}, ${w} ${l.at(-1)}`; }
}
class Collator extends Formatter {
	constructor(l, o) { super(l, o); hide(this, 'compare', this.compare.bind(this)); }
	format() { return ''; }
	compare(a, b) {
		const base = /^(base|accent)$/.test(this._o.sensitivity ?? ''), k = s => str(s).normalize('NFD').replace(/[\u0300-\u036f]/g, '').toLowerCase();
		if (this._o.numeric) {
			const p = s => k(s).split(/(\d+)/), x = p(a), y = p(b);
			for (let i = 0; i < x.length && i < y.length; i++) if (x[i] !== y[i]) return i % 2 ? x[i] - y[i] : x[i] < y[i] ? -1 : 1;
			if (x.length !== y.length) return x.length - y.length;
		}
		const x = k(a), y = k(b);
		return x < y ? -1 : x > y ? 1 : base || a === b ? 0 : a > b ? -1 : 1;
	}
}
class Segmenter extends Formatter { format() { return ''; } segment(s) { let i = 0; return (this._o.granularity === 'word' ? str(s).match(/[\p{L}\p{N}_']+|[^\p{L}\p{N}_']/gu) ?? [] : [...str(s)]).map(x => { const r = { segment: x, index: i, input: s, isWordLike: /[\p{L}\p{N}]/u.test(x) }; i += x.length; return r; }); } }
class DisplayNames extends Formatter { format() { return ''; } of(c) { return c; } }
class Locale {
	constructor(t, o = {}) { this.baseName = str(t); const p = this.baseName.split(/[-_]/); this.language = (o.language ?? p[0]).toLowerCase(); this.script = o.script ?? p.find((x, k) => k && x.length === 4); this.region = o.region ?? p.find((x, k) => k && /^([a-z]{2}|\d{3})$/i.test(x)); }
	toString() { return this.baseName; } maximize() { return this; } minimize() { return this; }
	getTextInfo() { return { direction: /^(ar|dv|fa|he|ps|ur|yi|ug|ckb|sd)$/.test(this.language) ? 'rtl' : 'ltr' }; } get textInfo() { return this.getTextInfo(); }
	getWeekInfo() { return { firstDay: 7, weekend: [6, 7], minimalDays: 1 }; } get weekInfo() { return this.getWeekInfo(); }
}
const Intl = { NumberFormat, DateTimeFormat, PluralRules, RelativeTimeFormat, ListFormat, Collator, Segmenter, DisplayNames, Locale, getCanonicalLocales: l => [].concat(l ?? []), supportedValuesOf: () => [] };
// (they are called without new, too)
for (const k of ['NumberFormat', 'DateTimeFormat', 'Collator']) Intl[k] = new Proxy(Intl[k], { apply: (C, t, a) => new C(...a) });
def(Number.prototype, 'toLocaleString', { value: function (l, o) { return new NumberFormat(l, o).format(this); }, writable: true, configurable: true });
def(Date.prototype, 'toLocaleString', { value: function (l, o) { return new DateTimeFormat(l, o && Object.keys(o).some(k => !/^(timeZone|hour12)$/.test(k)) ? o : { ...o, year: 'numeric', month: 'numeric', day: 'numeric', hour: 'numeric', minute: '2-digit', second: '2-digit' }).format(this); }, writable: true, configurable: true });
def(Date.prototype, 'toLocaleDateString', { value: function (l, o) { return new DateTimeFormat(l, o).format(this); }, writable: true, configurable: true });
def(Date.prototype, 'toLocaleTimeString', { value: function (l, o = {}) { return new DateTimeFormat(l, o.hour || o.minute || o.second || o.timeStyle ? o : { ...o, hour: 'numeric', minute: '2-digit', second: '2-digit' }).format(this); }, writable: true, configurable: true });
def(String.prototype, 'localeCompare', { value: function (b, l, o) { return new Collator(l, o).compare(str(this), str(b)); }, writable: true, configurable: true });
// a MessageChannel: two ports, each handing what is posted to the other, in a task
class MessagePort extends EventTarget {
	constructor() { super(); this._q = []; this.onmessage = null; this.onmessageerror = null; }
	postMessage(d) { const o = this._o; if (!o) return; setTimeout(() => { const e = new MessageEvent('message', { data: copyOf(d) }); e.origin = ''; e.ports = []; e.source = null; if (typeof o.onmessage === 'function') try { o.onmessage(e); } catch (x) { report(x); } fire(o, e); }, 0); }
	start() {} close() { if (this._o) this._o._o = null; this._o = null; }
}
class MessageChannel { constructor() { this.port1 = new MessagePort(); this.port2 = new MessagePort(); this.port1._o = this.port2; this.port2._o = this.port1; } }
const Range = function () { return document.createRange(); };
class PerformanceNavigation { get type() { return 0; } get redirectCount() { return 0; } }
Object.assign(PerformanceNavigation, { TYPE_NAVIGATE: 0, TYPE_RELOAD: 1, TYPE_BACK_FORWARD: 2, TYPE_RESERVED: 255 });
class PerformanceTiming {}
// no IndexedDB: the classes are there for the scripts that look, and every request
// fails, in a task, as a browser's does when storage is refused
class IDBRequest extends EventTarget { constructor() { super(); Object.assign(this, { readyState: 'pending', result: undefined, source: null, transaction: null, onsuccess: null, onerror: null, error: null }); } }
class IDBOpenDBRequest extends IDBRequest { constructor() { super(); this.onupgradeneeded = null; this.onblocked = null; } }
class IDBDatabase extends EventTarget {}
class IDBTransaction extends EventTarget {}
class IDBObjectStore {}
class IDBIndex {}
class IDBCursor {}
class IDBCursorWithValue extends IDBCursor {}
class IDBVersionChangeEvent extends Event { constructor(t, i = {}) { super(t, i); this.oldVersion = i.oldVersion ?? 0; this.newVersion = i.newVersion ?? null; } }
class IDBKeyRange {
	constructor(l, u, lo = false, uo = false) { this.lower = l; this.upper = u; this.lowerOpen = lo; this.upperOpen = uo; }
	static only(v) { return new IDBKeyRange(v, v); }
	static lowerBound(v, o) { return new IDBKeyRange(v, undefined, o); }
	static upperBound(v, o) { return new IDBKeyRange(undefined, v, false, o); }
	static bound(l, u, lo, uo) { return new IDBKeyRange(l, u, lo, uo); }
	includes(v) { return (this.lower === undefined || (this.lowerOpen ? v > this.lower : v >= this.lower)) && (this.upper === undefined || (this.upperOpen ? v < this.upper : v <= this.upper)); }
}
function noIDB() {
	const r = new IDBOpenDBRequest();
	r.error = new DOMException('IndexedDB is not available here', 'NotSupportedError');
	setTimeout(() => { r.readyState = 'done'; const e = new Event('error', { bubbles: true, cancelable: true }); if (typeof r.onerror === 'function') try { r.onerror(e); } catch (x) { report(x); } fire(r, e); }, 0);
	return r;
}
class IDBFactory { open() { return noIDB(); } deleteDatabase() { return noIDB(); } databases() { return Promise.resolve([]); } cmp(a, b) { return a < b ? -1 : a > b ? 1 : 0; } }
const indexedDB = new IDBFactory();
class AnimationEvent extends Event { constructor(t, i = {}) { super(t, i); this.animationName = i.animationName ?? ''; this.elapsedTime = i.elapsedTime ?? 0; this.pseudoElement = i.pseudoElement ?? ''; } }
class TransitionEvent extends Event { constructor(t, i = {}) { super(t, i); this.propertyName = i.propertyName ?? ''; this.elapsedTime = i.elapsedTime ?? 0; this.pseudoElement = i.pseudoElement ?? ''; } }
const globals = { window: G, self: G, frames: G, top: G, parent: G, document, location, history, navigator, console, performance, crypto, customElements, fetch,
	MessageChannel, MessagePort, CDATASection, ProcessingInstruction, Range, PerformanceNavigation, PerformanceTiming,
	indexedDB, IDBFactory, IDBRequest, IDBOpenDBRequest, IDBDatabase, IDBTransaction, IDBObjectStore, IDBIndex, IDBCursor, IDBCursorWithValue, IDBKeyRange, IDBVersionChangeEvent,
	AnimationEvent, TransitionEvent, WheelEvent, DragEvent, TouchEvent, CompositionEvent, ClipboardEvent, ErrorEvent, PromiseRejectionEvent, PopStateEvent, HashChangeEvent,
	StorageEvent, BeforeUnloadEvent, PageTransitionEvent, ProgressEvent, CloseEvent, MessageEvent, SubmitEvent, FormDataEvent, ToggleEvent, SecurityPolicyViolationEvent,
	localStorage: storage(), sessionStorage: storage(), Event, CustomEvent, UIEvent, MouseEvent, PointerEvent, KeyboardEvent, InputEvent, FocusEvent, EventTarget, Node, NodeList, HTMLCollection: NodeList, Text, Comment, CharacterData, Element, HTMLElement, SVGElement, Document, HTMLDocument: Document, DocumentFragment, ShadowRoot: class ShadowRoot extends DocumentFragment {}, DOMTokenList, CSSStyleDeclaration, DOMException, DOMRect, Attr, Storage,
	CanvasRenderingContext2D, CanvasGradient, CanvasPattern, Path2D, ImageData, TextMetrics, OffscreenCanvas,
	ShadowRoot, HTMLSlotElement, HTMLInputElement, HTMLTextAreaElement, HTMLButtonElement, HTMLSelectElement, HTMLOptionElement, HTMLFormElement, HTMLLabelElement, HTMLAnchorElement, HTMLImageElement, HTMLScriptElement, HTMLLinkElement, HTMLStyleElement, HTMLTemplateElement, HTMLDialogElement, HTMLMediaElement, HTMLCanvasElement, HTMLIFrameElement, HTMLTableElement, HTMLTableRowElement, HTMLDetailsElement, HTMLMetaElement, ...Others,
	MutationObserver, IntersectionObserver, ResizeObserver, PerformanceObserver, URL, URLSearchParams, Headers, Request, Response, WebSocket, ReadableStream, WritableStream, TransformStream, FormData, Blob, File, FileReader, CSSStyleSheet, DOMParser, XMLSerializer, TreeWalker, NodeIterator, Intl, XMLHttpRequest, AbortController, AbortSignal, TextEncoder, TextDecoder, btoa, atob, Audio, Image, Option,
	setTimeout, setInterval: (f, ms, ...a) => plan(f, ms, true, a), clearTimeout: clear, clearInterval: clear, clearImmediate: clear, requestAnimationFrame: f => plan(() => f(M.now()), 50, false, []), cancelAnimationFrame: clear, requestIdleCallback: f => plan(() => f({ didTimeout: false, timeRemaining: () => 10 }), 1, false, []), cancelIdleCallback: clear, setImmediate: (f, ...a) => plan(f, 0, false, a),
	reportError: e => report(e), structuredClone: v => copyOf(v), matchMedia: media, getComputedStyle: computed, getSelection: () => ({ rangeCount: 0, isCollapsed: true, removeAllRanges: quiet, addRange: quiet, toString: () => '', getRangeAt: () => document.createRange(), type: 'None', anchorNode: null }),
	alert: s => { M.ask('a', str(s ?? '')); }, confirm: s => M.ask('c', str(s ?? '')), prompt: (s, d) => M.ask('p', str(s ?? ''), str(d ?? '')), open: u => { if (u) M.go(absolute(u), false); return null; }, close: quiet, print: quiet, stop: quiet, focus: quiet, blur: quiet, postMessage: d => { const e = new Event('message'); e.data = d; e.origin = here.origin; e.source = G; setTimeout(() => fire(G, e), 0); },
	scroll: (x, y) => G.scrollTo(x, y), scrollTo: (x, y) => M.scroll(typeof x === 'object' ? x.top ?? 0 : y ?? 0), scrollBy: (x, y) => M.scroll(M.window()[2] + (typeof x === 'object' ? x.top ?? 0 : y ?? 0)),
	NodeFilter: { SHOW_ALL: -1, SHOW_ELEMENT: 1, SHOW_TEXT: 4, SHOW_COMMENT: 128, FILTER_ACCEPT: 1, FILTER_REJECT: 2, FILTER_SKIP: 3 }, CSS: { supports: () => false, escape: s => str(s).replace(/[^\w\u0080-\uffff-]|^\d/g, c => '\\' + c) }, isSecureContext: here.protocol === 'https:', origin: here.origin, name: '', closed: false, devicePixelRatio: 1, screenX: 0, screenY: 0, frameElement: null, opener: null, length: 0, event: undefined };
for (const k in globals) {
	const v = globals[k];
	if (typeof v === 'function' && v.name === '') Object.defineProperty(v, 'name', { value: k });	// (withFields's classes: named by their key)
	hide(G, k, v);
}
for (const [k, f] of Object.entries({ innerWidth: () => M.window()[0], innerHeight: () => M.window()[1], outerWidth: () => M.window()[0], outerHeight: () => M.window()[1], pageYOffset: () => M.window()[2], scrollY: () => M.window()[2], pageXOffset: () => 0, scrollX: () => 0,
	screen: () => { const [w, h] = M.window(); return { width: w, height: h, availWidth: w, availHeight: h, colorDepth: 24, pixelDepth: 24, orientation: { type: 'landscape-primary', angle: 0 } }; } })) def(G, k, { configurable: true, get: f, set(v) { hide(G, k, v); } });
def(G, 'location', { configurable: false, get: () => location, set(v) { location.href = v; } });
handlers(G);
G.Window = EventTarget;
for (const e of document.querySelectorAll('[onclick]')) clickable(e, 'click');
// (an element's id is a global, as long as nothing else has the name)
for (const i of M.find(1, '*')) {
	const k = M.get(i, 'id');
	if (k && !(k in G)) def(G, k, { configurable: true, get: () => document.getElementById(k) ?? undefined, set(v) { def(G, k, { value: v, writable: true, configurable: true, enumerable: true }); } });
}

// --- what the browser calls ------------------------------------------------------------------------------------------------------------
return {
	current(id) { document.currentScript = node(id); },
	ready() { document.readyState = 'interactive'; fire(document, new Event('readystatechange')); fire(document, new Event('DOMContentLoaded', { bubbles: true })); },
	loaded() { document.readyState = 'complete'; fire(document, new Event('readystatechange')); fire(G, new Event('load')); fire(G, new Event('pageshow')); },
	timers: due,
	nextTimer,				// (asked again after the microtasks a run leaves: they plan timers too)
	answer, wsOpened, wsMessage, wsClosed,
	odd: (k, id, root) => oddities[k](node(id), node(root)),
	// a module script that was started, or an error instead
	module(id, p, bad) {
		const done = what => id && this.event(id, what);
		if (!p) { log(bad); return done('error'); }
		p.then(() => done('load'), e => { report(e); done('load'); });
	},
	synced() { for (const e of [...waiting]) if (M.field(e._id, 'v') !== null || M.field(e._id, 'c') !== null) { waiting.delete(e); if (e._v !== undefined) e.value = e._v; if (e._c !== undefined) { if (e.localName === 'select') e.selectedIndex = e._c; else e.checked = e._c; } } },
	event(id, type, arg) {
		const t = id === 0 ? G : node(id), o = { bubbles: !/^(load|error|focus|blur|scroll|resize)$/.test(type), cancelable: true, composed: true };
		let e;
		if (type === 'click') { fire(t, new PointerEvent('pointerdown', o)); fire(t, new MouseEvent('mousedown', o)); fire(t, new PointerEvent('pointerup', o)); fire(t, new MouseEvent('mouseup', o)); e = new PointerEvent('click', o); }
		else if (/^key/.test(type)) { const code = { Enter: 13, Escape: 27, Tab: 9, Backspace: 8 }[arg] ?? str(arg).toUpperCase().charCodeAt(0); e = new KeyboardEvent(type, { ...o, key: arg, code: arg, keyCode: code, which: code }); }
		else if (type === 'input') e = new InputEvent(type, o);
		else e = new Event(type, o);
		e.isTrusted = true;
		if (fire(t, e)) return true;
		if (type === 'click') {
			const h = t.closest('a[href]')?.getAttribute('href') ?? '', l = t.closest('label');
			if (/^\s*javascript:/i.test(h)) { try { (0, eval)(decodeURIComponent(h.replace(/^\s*javascript:/i, ''))); } catch (x) { report(x); } return true; }
			if (h === '#' || (!h && t.localName === 'a')) return true;
			if (l && l.control && !l.control.contains(t) && !h) { act(l.control); return true; }
		}
		return false;
	},
};
})
