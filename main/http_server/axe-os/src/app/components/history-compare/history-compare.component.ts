import { Component, OnDestroy } from '@angular/core';
import { HttpClient } from '@angular/common/http';
import { Subject, catchError, forkJoin, of, switchMap, takeUntil } from 'rxjs';

// Lottup AxeOS: did it help? Averages before and after a moment, such as the
// day a new heatsink went on.

export interface IPeriod {
  records: number;
  intervalSeconds: number;
  hashrate?: number;
  errorPercentage?: number;
  temp?: number;
  vrTemp?: number;
  power?: number;
  fanspeed?: number;
}

interface IRow {
  label: string;
  unit: string;
  digits: string;
  before: number;
  after: number;
  change: number;       // in the unit itself for temperatures and percentages, otherwise in %
  changeUnit: string;
  verdict: 'better' | 'worse' | 'same';
}

const MIN_RECORDS = 4;    // an hour

@Component({
  selector: 'app-history-compare',
  templateUrl: './history-compare.component.html',
  standalone: false
})
export class HistoryCompareComponent implements OnDestroy {
  public moment: string;
  public days = 1;
  public readonly lengths = [
    { label: '24 hours', days: 1 },
    { label: '3 days', days: 3 },
    { label: '7 days', days: 7 },
    { label: '14 days', days: 14 },
  ];

  public before?: IPeriod;
  public after?: IPeriod;
  public rows: IRow[] = [];
  public failed = false;

  private compare$ = new Subject<number>();
  private destroy$ = new Subject<void>();

  constructor(private http: HttpClient) {
    this.moment = this.toLocalInput(new Date(Date.now() - 86400000));
    this.compare$.pipe(
      switchMap(at => forkJoin([
        this.period(at - this.days * 86400, at),
        this.period(at, at + this.days * 86400),
      ]).pipe(catchError(() => of(undefined)))),
      takeUntil(this.destroy$)
    ).subscribe(r => {
      this.failed = !r;
      [this.before, this.after] = r ?? [undefined, undefined];
      this.rows = this.enough ? this.buildRows(this.before!, this.after!) : [];
    });
  }

  private period(from: number, to: number) {
    return this.http.get<IPeriod>(`/api/lottup/history/period?from=${from}&to=${to}`);
  }

  /** What <input type="datetime-local"> takes: local time, no seconds. */
  private toLocalInput(d: Date): string {
    return new Date(d.getTime() - d.getTimezoneOffset() * 60000).toISOString().slice(0, 16);
  }

  compare() {
    const at = Math.floor(new Date(this.moment).getTime() / 1000);
    if (at > 0) this.compare$.next(at);
  }

  setDays(days: number) {
    this.days = days;
    if (this.before) this.compare();
  }

  get enough(): boolean {
    return (this.before?.records ?? 0) >= MIN_RECORDS && (this.after?.records ?? 0) >= MIN_RECORDS;
  }

  /** How many hours of mining the averages are based on. */
  hoursOf(p?: IPeriod): number {
    return p ? Math.round(p.records * p.intervalSeconds / 3600) : 0;
  }

  /** One side has much less data than the other, so day and night may not cancel out. */
  get uneven(): boolean {
    const a = this.before?.records ?? 0, b = this.after?.records ?? 0;
    return Math.min(a, b) < Math.max(a, b) * 0.75;
  }

  private buildRows(b: IPeriod, a: IPeriod): IRow[] {
    const jth = (p: IPeriod) => p.hashrate ? p.power! / (p.hashrate / 1000) : 0;
    const row = (label: string, unit: string, digits: string, before: number, after: number,
                 good: 'up' | 'down', relative: boolean, noise: number): IRow | undefined => {
      if (!(before > 0) && !(after > 0)) return undefined;    // no such sensor
      if (relative && !(before > 0)) return undefined;
      const change = relative ? (after - before) / before * 100 : after - before;
      const verdict = Math.abs(change) < noise ? 'same' : (change > 0) === (good === 'up') ? 'better' : 'worse';
      return { label, unit, digits, before, after, change, changeUnit: relative ? '%' : unit, verdict };
    };
    return [
      row('Hashrate', 'GH/s', '1.0-0', b.hashrate!, a.hashrate!, 'up', true, 1),
      row('Efficiency', 'J/TH', '1.1-1', jth(b), jth(a), 'down', true, 1),
      row('Power', 'W', '1.1-1', b.power!, a.power!, 'down', true, 1),
      row('ASIC temperature', '°C', '1.1-1', b.temp!, a.temp!, 'down', false, 0.5),
      row('Regulator temperature', '°C', '1.1-1', b.vrTemp!, a.vrTemp!, 'down', false, 0.5),
      row('Fan', '%', '1.0-0', b.fanspeed!, a.fanspeed!, 'down', false, 1),
      row('ASIC errors', '%', '1.2-2', b.errorPercentage!, a.errorPercentage!, 'down', false, 0.1),
    ].filter((r): r is IRow => !!r);
  }

  ngOnDestroy() {
    this.destroy$.next();
    this.destroy$.complete();
  }
}
