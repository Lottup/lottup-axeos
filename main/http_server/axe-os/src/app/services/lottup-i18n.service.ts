import { Injectable } from '@angular/core';
import { BehaviorSubject } from 'rxjs';
import { PT_PATTERNS, PT_TEXTS } from '../i18n/pt';

// Lottup AxeOS: interface language. English is the source; Portuguese (PT-PT)
// is applied by translating the text on screen against a dictionary, so the
// original AxeOS pages can be translated without editing their templates.
// Switching back to English restores the original text.

export type Lang = 'en' | 'pt';

const LANG_KEY = 'LOTTUP_LANG';
const SKIP_TAGS = new Set(['SCRIPT', 'STYLE', 'TEXTAREA', 'INPUT', 'CODE', 'PRE', 'SELECT', 'OPTION']);
const ATTRS = ['placeholder', 'title', 'aria-label'];

interface Pattern { re: RegExp; to: string }

function savedLang(): Lang {
  try { return localStorage.getItem(LANG_KEY) === 'pt' ? 'pt' : 'en'; } catch { return 'en'; }
}

// The language in use, for pipes and helpers that format text without the service.
let currentLang: Lang = savedLang();
export function activeLang(): Lang {
  return currentLang;
}

@Injectable({ providedIn: 'root' })
export class LottupI18nService {
  public readonly lang$: BehaviorSubject<Lang>;

  private exact = new Map<string, string>();
  private patterns: Pattern[] = [];
  private observer?: MutationObserver;
  // Original text of every node we changed, so English can be put back.
  private originals = new WeakMap<Node, string>();
  private translatedTo = new WeakMap<Node, string>();
  private touched: WeakRef<Node>[] = [];
  private attrOriginals = new WeakMap<Element, Record<string, string>>();
  private touchedElements: WeakRef<Element>[] = [];

  constructor() {
    for (const [en, pt] of Object.entries(PT_TEXTS)) this.exact.set(this.norm(en), pt);
    for (const [en, pt] of PT_PATTERNS) {
      const escaped = this.norm(en).split('{}').map(p => p.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')).join('(.+?)');
      this.patterns.push({ re: new RegExp(`^${escaped}$`), to: pt });
    }

    const saved = savedLang();
    currentLang = saved;
    this.lang$ = new BehaviorSubject<Lang>(saved);
    if (saved === 'pt') this.start();
  }

  get lang(): Lang {
    return this.lang$.value;
  }

  setLang(lang: Lang) {
    if (lang === this.lang) return;
    try { localStorage.setItem(LANG_KEY, lang); } catch { }
    currentLang = lang;
    this.lang$.next(lang);
    if (lang === 'pt') this.start();
    else this.stop();
  }

  /** For code that builds text itself (toasts, etc.). */
  t(text: string): string {
    return this.lang === 'pt' ? (this.translate(text) ?? text) : text;
  }

  private norm(s: string): string {
    return s.replace(/\s+/g, ' ').trim();
  }

  private translate(text: string): string | undefined {
    const key = this.norm(text);
    if (!key || !/[A-Za-z]/.test(key)) return undefined;
    const hit = this.exact.get(key);
    if (hit !== undefined) return hit;
    for (const p of this.patterns) {
      const m = key.match(p.re);
      if (m) {
        let i = 1;
        return p.to.replace(/\{\}/g, () => {
          const group = m[i++] ?? '';
          return this.translate(group) ?? group;
        });
      }
    }
    return undefined;
  }

  private start() {
    document.documentElement.lang = 'pt-PT';
    this.walk(document.body);
    if (this.observer) return;
    this.observer = new MutationObserver(mutations => {
      if (this.lang !== 'pt') return;
      for (const m of mutations) {
        if (m.type === 'characterData') this.translateNode(m.target);
        else if (m.type === 'attributes' && m.target instanceof Element) this.translateAttrs(m.target);
        else m.addedNodes.forEach(n => this.walk(n));
      }
    });
    this.observer.observe(document.body, {
      subtree: true, childList: true, characterData: true,
      attributes: true, attributeFilter: ATTRS,
    });
  }

  private stop() {
    document.documentElement.lang = 'en';
    this.observer?.disconnect();
    this.observer = undefined;
    for (const ref of this.touched) {
      const node = ref.deref();
      const original = node && this.originals.get(node);
      if (node && original !== undefined && node.nodeValue === this.translatedTo.get(node)) node.nodeValue = original;
    }
    for (const ref of this.touchedElements) {
      const el = ref.deref();
      const saved = el && this.attrOriginals.get(el);
      if (el && saved) for (const [a, v] of Object.entries(saved)) el.setAttribute(a, v);
    }
    this.touched = [];
    this.touchedElements = [];
    this.originals = new WeakMap();
    this.translatedTo = new WeakMap();
    this.attrOriginals = new WeakMap();
  }

  private skipped(el: Element | null): boolean {
    for (let e = el; e; e = e.parentElement) {
      if (SKIP_TAGS.has(e.tagName) || e.classList?.contains('notranslate') || (e as HTMLElement).isContentEditable) return true;
    }
    return false;
  }

  private walk(root: Node) {
    if (root.nodeType === Node.TEXT_NODE) {
      this.translateNode(root);
      return;
    }
    if (!(root instanceof Element) || this.skipped(root)) return;
    this.translateAttrs(root);
    const walker = document.createTreeWalker(root, NodeFilter.SHOW_TEXT | NodeFilter.SHOW_ELEMENT);
    let n: Node | null = walker.nextNode();
    while (n) {
      if (n.nodeType === Node.TEXT_NODE) this.translateNode(n);
      else if (n instanceof Element) this.translateAttrs(n);
      n = walker.nextNode();
    }
  }

  private translateNode(node: Node) {
    const value = node.nodeValue;
    if (!value || value === this.translatedTo.get(node) || this.skipped(node.parentElement)) return;
    const out = this.translate(value);
    if (out === undefined) return;
    const lead = value.match(/^\s*/)?.[0] ?? '';
    const trail = value.match(/\s*$/)?.[0] ?? '';
    const next = lead + out + trail;
    if (!this.originals.has(node)) this.touched.push(new WeakRef(node));
    this.originals.set(node, value);
    this.translatedTo.set(node, next);
    node.nodeValue = next;
  }

  private translateAttrs(el: Element) {
    if (SKIP_TAGS.has(el.tagName) && el.tagName !== 'INPUT' && el.tagName !== 'TEXTAREA') return;
    for (const a of ATTRS) {
      const v = el.getAttribute(a);
      if (!v) continue;
      const saved = this.attrOriginals.get(el) ?? {};
      if (saved[a] !== undefined && this.translate(saved[a]) === v) continue;
      const out = this.translate(v);
      if (out === undefined) continue;
      if (!this.attrOriginals.has(el)) this.touchedElements.push(new WeakRef(el));
      saved[a] = v;
      this.attrOriginals.set(el, saved);
      el.setAttribute(a, out);
    }
  }
}
