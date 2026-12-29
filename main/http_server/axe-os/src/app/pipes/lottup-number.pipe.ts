import { Pipe, PipeTransform } from '@angular/core';
import { activeLang } from '../services/lottup-i18n.service';

// Lottup AxeOS: like Angular's number pipe, but in the interface language
// instead of always en-US, and not in the browser's language the way
// toLocaleString() is. So 15627 reads "15,627" in English and "15 627" in
// Portuguese, on every machine.
// Not pure, so numbers follow a language switch without a reload.

/** For toLocaleString() and Intl: the interface language, not the browser's. */
export function lottupLocale(): string {
  return activeLang() === 'pt' ? 'pt-PT' : 'en-US';
}

/** `digits` as in Angular: '1.0-3' is at least 0 and at most 3 decimals. */
export function lottupNumber(value: number, digits = '1.0-3'): string {
  const [, min, max] = /^\d+\.(\d+)-(\d+)$/.exec(digits) ?? [];
  return new Intl.NumberFormat(lottupLocale(), {
    minimumFractionDigits: Number(min ?? 0),
    maximumFractionDigits: Number(max ?? 3),
  }).format(value);
}

@Pipe({
  name: 'lottupNumber',
  pure: false
})
export class LottupNumberPipe implements PipeTransform {
  transform(value: number | null | undefined, digits?: string): string | null {
    return value === null || value === undefined ? null : lottupNumber(value, digits);
  }
}
