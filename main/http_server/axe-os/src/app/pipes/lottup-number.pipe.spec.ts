import { TestBed } from '@angular/core/testing';

import { LottupNumberPipe, lottupLocale, lottupNumber } from './lottup-number.pipe';
import { HashSuffixPipe } from './hash-suffix.pipe';
import { money } from '../services/lottup-electricity';
import { LottupI18nService } from '../services/lottup-i18n.service';

describe('LottupNumberPipe', () => {
  const plain = (text: string | null) => (text ?? '').replace(/\s/g, ' ');
  const inPortuguese = (check: () => void) => {
    const i18n = TestBed.inject(LottupI18nService);
    try {
      i18n.setLang('pt');
      check();
    } finally {
      i18n.setLang('en');
    }
  };

  it('writes English numbers in English', () => {
    expect(lottupLocale()).toBe('en-US');
    expect(new LottupNumberPipe().transform(15627.5, '1.0-0')).toBe('15,628');
    expect(lottupNumber(1234.5678)).toBe('1,234.568');
    expect(lottupNumber(60, '1.1-1')).toBe('60.0');
    expect(new LottupNumberPipe().transform(null)).toBeNull();
    expect(money(34.62, '€')).toBe('34.62 €');
    expect(new HashSuffixPipe().transform(1.5, { tickmark: true })).toBe('1.5 Gh/s');
  });

  it('writes Portuguese numbers in Portuguese, whatever the browser is set to', () => {
    inPortuguese(() => {
      expect(lottupLocale()).toBe('pt-PT');
      expect(plain(new LottupNumberPipe().transform(15627.5, '1.0-0'))).toBe('15 628');
      expect(plain(lottupNumber(12345.678))).toBe('12 345,678');
      expect(lottupNumber(60, '1.1-1')).toBe('60,0');
      expect(money(34.62, '€')).toBe('34,62 €');
      expect(new HashSuffixPipe().transform(1.5, { tickmark: true })).toBe('1,5 Gh/s');
    });
  });
});
