import { Pipe, PipeTransform } from '@angular/core';
import { activeLang } from '../services/lottup-i18n.service';

// Lottup AxeOS: Portuguese unit names (singular, plural) for the long form.
const PT_UNITS: { [key: string]: [string, string] } = {
  'year': ['ano', 'anos'],
  'month': ['mês', 'meses'],
  'week': ['semana', 'semanas'],
  'day': ['dia', 'dias'],
  'hour': ['hora', 'horas'],
  'minute': ['minuto', 'minutos'],
  'second': ['segundo', 'segundos']
};

@Pipe({
    name: 'dateAgo',
    pure: false
})
export class DateAgoPipe implements PipeTransform {
  private static _this = new DateAgoPipe();

  public static transform(value: number, args?: any): string {
    return this._this.transform(value, args);
  }

  transform(value: any, args?: any): any {
    if (value !== undefined && value !== null && value !== '') {
      let seconds = Math.floor(Number(value));
      if (seconds > 1e9) {
        seconds = Math.floor((Date.now() - seconds) / 1000);
      }
      if (isNaN(seconds) || seconds < 0) return value;
      const pt = activeLang() === 'pt';
      if (!args?.strict && seconds < 29) // less than 30 seconds ago will show as 'Just now'
        return pt ? 'Agora mesmo' : 'Just now';
      const intervals: { [key: string]: number } = {
        'year': 31536000,
        'month': 2592000,
        'week': 604800,
        'day': 86400,
        'hour': 3600,
        'minute': 60,
        'second': 1
      };
      let result = '';
      let shownIntervals = 0;
      for (const i in intervals) {
        if (args?.intervals && shownIntervals >= args.intervals) break;
        const counter = Math.floor(seconds / intervals[i]);
        if (counter > 0) {
          if (result) result += args?.short ? ' ' : ', ';
          const unit = pt ? PT_UNITS[i][counter > 1 ? 1 : 0] : i + (counter > 1 ? 's' : '');
          result += counter + (args?.short ? i[0] : ' ' + unit);
          seconds -= intervals[i] * counter
        }
        if (result) shownIntervals++;
      }
      return result;
    }
    return value;
  }
}
