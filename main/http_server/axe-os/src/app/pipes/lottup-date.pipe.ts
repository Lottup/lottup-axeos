import { formatDate } from '@angular/common';
import { Pipe, PipeTransform } from '@angular/core';
import { activeLang } from '../services/lottup-i18n.service';

// Lottup AxeOS: like Angular's date pipe, but with day and month names in
// Portuguese when the interface is in Portuguese. Numeric formats
// (yyyy-MM-dd HH:mm) are the same in both languages.
// Not pure, so dates follow a language switch without a reload.

const PT_PARTS: Record<string, Intl.DateTimeFormatOptions> = {
  EEE: { weekday: 'short' },
  d: { day: 'numeric' },
  // pt-PT writes a short month as a number (22/12), so spell it out (22 de dezembro)
  MMM: { month: 'long' },
  yyyy: { year: 'numeric' },
};

@Pipe({
  name: 'lottupDate',
  pure: false
})
export class LottupDatePipe implements PipeTransform {
  transform(value: number | string | Date | null | undefined, format = 'mediumDate'): string | null {
    if (value === null || value === undefined || value === '') return null;
    if (activeLang() === 'pt' && /EEE|MMM/.test(format)) {
      const options: Intl.DateTimeFormatOptions = {};
      for (const token of format.split(/\s+/)) Object.assign(options, PT_PARTS[token]);
      return new Intl.DateTimeFormat('pt-PT', options).format(new Date(value));
    }
    return formatDate(value, format, 'en-US');
  }
}
