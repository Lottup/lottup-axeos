import { Component, OnDestroy } from '@angular/core';
import { HttpClient } from '@angular/common/http';
import { Subject, catchError, of, switchMap, takeUntil, timer } from 'rxjs';
import { ICheapWindow, IElectricity, hasPrices, money, priceAt } from 'src/app/services/lottup-electricity';

// Lottup AxeOS: long-term history (15 minute averages, 30 days, survives restarts).

interface IHistory {
  intervalSeconds: number;
  persistent: boolean;
  timestamp: number[];
  hashrate: number[];
  errorPercentage: number[];
  temp: number[];
  vrTemp: number[];
  power: number[];
  fanspeed: number[];
}

type Metric = 'hashrate' | 'temp' | 'power' | 'errorPercentage';

@Component({
  selector: 'app-history',
  templateUrl: './history.component.html',
  standalone: false
})
export class HistoryComponent implements OnDestroy {
  public history?: IHistory;
  public hours = 24;
  public metric: Metric = 'hashrate';
  public chartData: any;
  public chartOptions: any;
  public electricity?: IElectricity;
  private cheapWindow: ICheapWindow = { cheapStart: 1320, cheapEnd: 480 };

  public readonly ranges = [
    { label: '24 hours', hours: 24 },
    { label: '3 days', hours: 72 },
    { label: '7 days', hours: 168 },
    { label: '30 days', hours: 720 },
  ];
  public readonly metrics: { key: Metric; label: string }[] = [
    { key: 'hashrate', label: 'Hashrate' },
    { key: 'temp', label: 'Temperature' },
    { key: 'power', label: 'Power' },
    { key: 'errorPercentage', label: 'ASIC errors' },
  ];

  private reload$ = new Subject<void>();
  private destroy$ = new Subject<void>();

  constructor(private http: HttpClient) {
    this.http.get<any>('/api/lottup/settings').pipe(catchError(() => of(undefined))).subscribe(s => {
      if (!s) return;
      this.electricity = s.electricity;
      this.cheapWindow = { cheapStart: s.schedule.cheapStart, cheapEnd: s.schedule.cheapEnd };
    });
    this.reload$.pipe(
      switchMap(() => timer(0, 60000)),
      switchMap(() => this.http.get<IHistory>(`/api/lottup/history?hours=${this.hours}`).pipe(catchError(() => of(undefined)))),
      takeUntil(this.destroy$)
    ).subscribe(h => {
      if (!h) return;
      this.history = h;
      this.buildChart();
    });
    this.reload$.next();
  }

  setRange(hours: number) {
    this.hours = hours;
    this.reload$.next();
  }

  setMetric(metric: Metric) {
    this.metric = metric;
    this.buildChart();
  }

  get points(): number {
    return this.history?.timestamp.length ?? 0;
  }

  average(values?: number[]): number {
    const v = (values ?? []).filter(x => x > 0);
    return v.length ? v.reduce((a, b) => a + b, 0) / v.length : 0;
  }

  /** kWh used over the selected range, from the average power. */
  get energyKwh(): number {
    if (!this.history || !this.points) return 0;
    return this.average(this.history.power) * this.points * this.history.intervalSeconds / 3600 / 1000;
  }

  get hasPrices(): boolean {
    return hasPrices(this.electricity);
  }

  /** What the selected range cost, each point priced at the time it happened. */
  get cost(): number {
    if (!this.history || !this.electricity) return 0;
    const h = this.history;
    let total = 0;
    for (let i = 0; i < h.timestamp.length; i++) {
      const kwh = h.power[i] * h.intervalSeconds / 3600 / 1000;
      const when = h.timestamp[i] ? new Date(h.timestamp[i] * 1000) : new Date();
      total += kwh * priceAt(when, this.electricity, this.cheapWindow);
    }
    return total;
  }

  money(value: number): string {
    return money(value, this.electricity?.currency ?? '');
  }

  private buildChart() {
    if (!this.history) return;
    const style = getComputedStyle(document.documentElement);
    const primary = style.getPropertyValue('--color-primary').trim() || '#ff5a1f';
    const secondary = style.getPropertyValue('--color-text-secondary').trim() || '#888';
    const border = style.getPropertyValue('--color-border-content').trim() || '#333';

    const h = this.history;
    const labels = h.timestamp.map(t => t ? new Date(t * 1000) : null)
      .map(d => d ? (this.hours > 48
        ? `${d.getDate()}/${d.getMonth() + 1} ${d.getHours().toString().padStart(2, '0')}h`
        : `${d.getHours().toString().padStart(2, '0')}:${d.getMinutes().toString().padStart(2, '0')}`) : '');

    const datasets: any[] = [];
    const line = (label: string, data: number[], color: string, dashed = false) => ({
      label, data, borderColor: color, backgroundColor: color, pointRadius: 0, borderWidth: 2, tension: 0.3,
      borderDash: dashed ? [4, 4] : [],
    });

    switch (this.metric) {
      case 'hashrate': datasets.push(line('Hashrate (GH/s)', h.hashrate, primary)); break;
      case 'temp':
        datasets.push(line('ASIC (°C)', h.temp, primary));
        datasets.push(line('Regulator (°C)', h.vrTemp, secondary, true));
        break;
      case 'power': datasets.push(line('Power (W)', h.power, primary)); break;
      case 'errorPercentage': datasets.push(line('ASIC errors (%)', h.errorPercentage, primary)); break;
    }

    this.chartData = { labels, datasets };
    this.chartOptions = {
      maintainAspectRatio: false,
      animation: false,
      interaction: { mode: 'index', intersect: false },
      plugins: { legend: { labels: { color: secondary } } },
      scales: {
        x: { ticks: { color: secondary, maxTicksLimit: 8, autoSkip: true }, grid: { color: border } },
        y: { ticks: { color: secondary }, grid: { color: border } },
      },
    };
  }

  ngOnDestroy() {
    this.destroy$.next();
    this.destroy$.complete();
  }
}
