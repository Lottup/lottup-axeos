import { Component, OnDestroy } from '@angular/core';
import { HttpClient } from '@angular/common/http';
import { Subject, catchError, forkJoin, of, switchMap, takeUntil, timer } from 'rxjs';
import { ICheapWindow, IElectricity, costOf, hasPrices, money } from 'src/app/services/lottup-electricity';

// Lottup AxeOS: your real odds of finding a block, solo.

interface IInfo {
  hashRate: number;              // GH/s
  power: number;                 // W
  hashRate_1h?: number;
  networkDifficulty: number;
  bestDiff: number;
  bestSessionDiff: number;
  blockFound: number;
  blockHeight?: number;
  coinbaseValueUserSatoshis?: number;
  totalUptimeSeconds?: number;
  uptimeSeconds: number;
}

interface IPrices {
  [currency: string]: number;
}

interface IDifficultyAdjustment {
  progressPercent: number;
  difficultyChange: number;
  estimatedRetargetDate: number;   // ms
  remainingBlocks: number;
}

const NETWORK_INFO_KEY = 'LOTTUP_NETWORK_INFO';
const MEMPOOL = 'https://mempool.space/api/v1';

interface IScoreboardEntry {
  difficulty: number;
  ntime: number;
}

@Component({
  selector: 'app-lottery',
  templateUrl: './lottery.component.html',
  standalone: false
})
export class LotteryComponent implements OnDestroy {
  public info?: IInfo;
  public top: IScoreboardEntry[] = [];
  public electricity?: IElectricity;
  public payout?: { state: string; detail: string };
  private cheapWindow: ICheapWindow = { cheapStart: 1320, cheapEnd: 480 };

  public networkInfo = false;
  public prices?: IPrices;
  public adjustment?: IDifficultyAdjustment;

  private destroy$ = new Subject<void>();
  private network$ = new Subject<void>();

  constructor(private http: HttpClient) {
    this.http.get<any>('/api/lottup/settings').pipe(catchError(() => of(undefined))).subscribe(s => {
      if (!s) return;
      this.electricity = s.electricity;
      this.payout = s.payout;
      this.cheapWindow = { cheapStart: s.schedule.cheapStart, cheapEnd: s.schedule.cheapEnd };
    });
    try { this.networkInfo = localStorage.getItem(NETWORK_INFO_KEY) === 'on'; } catch { }
    if (this.networkInfo) this.startNetworkInfo();

    timer(0, 10000).pipe(
      switchMap(() => forkJoin({
        info: this.http.get<IInfo>('/api/system/info').pipe(catchError(() => of(undefined))),
        top: this.http.get<IScoreboardEntry[]>('/api/system/scoreboard').pipe(catchError(() => of([] as IScoreboardEntry[]))),
      })),
      takeUntil(this.destroy$)
    ).subscribe(({ info, top }) => {
      if (info) this.info = info;
      this.top = (top || []).slice(0, 5);
    });
  }

  /** Hashes needed on average to find a block. */
  private get hashesPerBlock(): number {
    return (this.info?.networkDifficulty ?? 0) * 2 ** 32;
  }

  private get hashesPerSecond(): number {
    const gh = this.info?.hashRate_1h || this.info?.hashRate || 0;
    return gh * 1e9;
  }

  get networkHashrate(): number {
    return this.hashesPerBlock / 600;
  }

  get shareOfNetwork(): number {
    return this.networkHashrate ? this.hashesPerSecond / this.networkHashrate : 0;
  }

  get expectedSeconds(): number {
    return this.hashesPerSecond ? this.hashesPerBlock / this.hashesPerSecond : Infinity;
  }

  /** Chance of at least one block in `seconds`. */
  chance(seconds: number): number {
    const e = this.expectedSeconds;
    return isFinite(e) ? -Math.expm1(-seconds / e) : 0;
  }

  oneIn(seconds: number): string {
    const p = this.chance(seconds);
    return p > 0 ? this.bigNumber(1 / p) : '∞';
  }

  get rewardBtc(): number {
    return (this.info?.coinbaseValueUserSatoshis ?? 0) / 1e8;
  }

  get bestVsNetwork(): number {
    return this.info?.networkDifficulty ? this.info.bestDiff / this.info.networkDifficulty : 0;
  }

  get timesAway(): string {
    const r = this.bestVsNetwork;
    return r > 0 ? this.bigNumber(1 / r) : '∞';
  }

  get lifetimeChance(): number {
    return this.chance(this.info?.totalUptimeSeconds ?? this.info?.uptimeSeconds ?? 0);
  }

  get hasPrices(): boolean {
    return hasPrices(this.electricity);
  }

  /** Electricity cost of running at today's power for `seconds`. */
  cost(seconds: number): string {
    if (!this.electricity || !this.info) return '';
    return money(costOf(this.info.power, seconds, this.electricity, this.cheapWindow), this.electricity.currency);
  }

  // ---- Network context from mempool.space (opt-in, the browser connects) ----

  enableNetworkInfo() {
    try { localStorage.setItem(NETWORK_INFO_KEY, 'on'); } catch { }
    this.networkInfo = true;
    this.startNetworkInfo();
  }

  disableNetworkInfo() {
    try { localStorage.removeItem(NETWORK_INFO_KEY); } catch { }
    this.networkInfo = false;
    this.prices = undefined;
    this.adjustment = undefined;
    this.network$.next();
  }

  private startNetworkInfo() {
    this.network$.next();
    timer(0, 10 * 60 * 1000).pipe(
      switchMap(() => forkJoin({
        prices: this.http.get<IPrices>(`${MEMPOOL}/prices`).pipe(catchError(() => of(undefined))),
        adjustment: this.http.get<IDifficultyAdjustment>(`${MEMPOOL}/difficulty-adjustment`).pipe(catchError(() => of(undefined))),
      })),
      takeUntil(this.network$),
      takeUntil(this.destroy$)
    ).subscribe(({ prices, adjustment }) => {
      if (prices) this.prices = prices;
      if (adjustment) this.adjustment = adjustment;
    });
  }

  /** Currency code for prices: follows the electricity currency when it can. */
  get fiat(): string {
    const symbol = (this.electricity?.currency ?? '').trim().toUpperCase();
    const map: Record<string, string> = { '\u20ac': 'EUR', 'EUR': 'EUR', '$': 'USD', 'USD': 'USD', '\u00a3': 'GBP', 'GBP': 'GBP',
      'CHF': 'CHF', 'CAD': 'CAD', 'AUD': 'AUD', '\u00a5': 'JPY', 'JPY': 'JPY' };
    return map[symbol] ?? 'EUR';
  }

  get btcPrice(): number {
    return this.prices?.[this.fiat] ?? 0;
  }

  fiatMoney(value: number): string {
    return value.toLocaleString(undefined, { style: 'currency', currency: this.fiat, maximumFractionDigits: value >= 1000 ? 0 : 2 });
  }

  /** Average reward per year: the odds times what a block pays. */
  get expectedValuePerYear(): number {
    return this.chance(365.25 * 86400) * this.rewardBtc * this.btcPrice;
  }

  /** Odds per year after the next difficulty change, at today's hashrate. */
  get oneInAfterAdjustment(): string {
    if (!this.adjustment || !isFinite(this.expectedSeconds)) return '';
    const e = this.expectedSeconds * (1 + this.adjustment.difficultyChange / 100);
    const p = -Math.expm1(-365.25 * 86400 / e);
    return p > 0 ? this.bigNumber(1 / p) : '';
  }

  bigNumber(n: number): string {
    if (!isFinite(n)) return '∞';
    const units = [
      { v: 1e12, s: ' trillion' },
      { v: 1e9, s: ' billion' },
      { v: 1e6, s: ' million' },
      { v: 1e3, s: ' thousand' },
    ];
    for (const u of units) {
      if (n >= u.v) return `${(n / u.v).toFixed(n / u.v >= 100 ? 0 : 1)}${u.s}`;
    }
    return n.toFixed(0);
  }

  hashrate(hs: number): string {
    const units = ['H/s', 'kH/s', 'MH/s', 'GH/s', 'TH/s', 'PH/s', 'EH/s', 'ZH/s'];
    let i = 0;
    while (hs >= 1000 && i < units.length - 1) { hs /= 1000; i++; }
    return `${hs.toFixed(hs >= 100 ? 0 : 1)} ${units[i]}`;
  }

  duration(seconds: number): string {
    if (!isFinite(seconds)) return 'forever';
    const year = 365.25 * 86400;
    if (seconds >= year) return `${this.bigNumber(seconds / year)} years`;
    if (seconds >= 86400) return `${(seconds / 86400).toFixed(0)} days`;
    return `${(seconds / 3600).toFixed(1)} hours`;
  }

  percent(p: number): string {
    if (p <= 0) return '0%';
    if (p >= 0.01) return `${(p * 100).toFixed(2)}%`;
    const digits = Math.max(2, Math.ceil(-Math.log10(p * 100)) + 1);
    return `${(p * 100).toFixed(Math.min(digits, 12))}%`;
  }

  ngOnDestroy() {
    this.destroy$.next();
    this.destroy$.complete();
  }
}
