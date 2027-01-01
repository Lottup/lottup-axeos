// Lottup AxeOS: electricity cost helpers shared by the Lottery and History pages.

import { lottupLocale } from '../pipes/lottup-number.pipe';

export interface IElectricity {
  price: number;        // normal / peak price per kWh
  cheapPrice: number;   // cheap-hours price per kWh, 0 = single tariff
  currency: string;
}

export interface ICheapWindow {
  cheapStart: number;   // minutes after midnight
  cheapEnd: number;
}

/** The periods the dashboard and the Swarm page show a cost for. */
export const COST_PERIODS = [
  { label: 'Day', days: 1 },
  { label: 'Week', days: 7 },
  { label: 'Month', days: 30.44 },
  { label: 'Year', days: 365.25 },
];

export function hasPrices(e?: IElectricity): boolean {
  return !!e && e.price > 0;
}

function inWindow(minute: number, w: ICheapWindow): boolean {
  if (w.cheapStart === w.cheapEnd) return false;
  return w.cheapStart < w.cheapEnd
    ? minute >= w.cheapStart && minute < w.cheapEnd
    : minute >= w.cheapStart || minute < w.cheapEnd;
}

/** Price per kWh at a given moment. */
export function priceAt(date: Date, e: IElectricity, w: ICheapWindow): number {
  if (!(e.cheapPrice > 0)) return e.price;
  return inWindow(date.getHours() * 60 + date.getMinutes(), w) ? e.cheapPrice : e.price;
}

/** Average price per kWh over a day, for a miner running around the clock. */
export function dailyAveragePrice(e: IElectricity, w: ICheapWindow): number {
  if (!(e.cheapPrice > 0)) return e.price;
  const cheapMinutes = w.cheapStart === w.cheapEnd ? 0 : (w.cheapEnd - w.cheapStart + 1440) % 1440;
  return (cheapMinutes * e.cheapPrice + (1440 - cheapMinutes) * e.price) / 1440;
}

/** Cost of running at `watts` for `seconds` at the day's average price. */
export function costOf(watts: number, seconds: number, e: IElectricity, w: ICheapWindow): number {
  return watts / 1000 * seconds / 3600 * dailyAveragePrice(e, w);
}

export function money(value: number, currency: string): string {
  if (!isFinite(value)) return '∞';
  const digits = value >= 100 ? 0 : 2;
  const text = value >= 1e6
    ? `${(value / 1e6).toFixed(1)} million`
    : value.toLocaleString(lottupLocale(), { minimumFractionDigits: digits, maximumFractionDigits: digits });
  return `${text} ${currency}`;
}
