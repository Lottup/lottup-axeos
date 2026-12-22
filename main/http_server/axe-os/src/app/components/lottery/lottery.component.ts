import { Component, OnDestroy } from '@angular/core';
import { HttpClient } from '@angular/common/http';
import { Subject, catchError, forkJoin, of, switchMap, takeUntil, timer } from 'rxjs';
import { ICheapWindow, IElectricity, costOf, hasPrices, money } from 'src/app/services/lottup-electricity';
import { LottupI18nService } from 'src/app/services/lottup-i18n.service';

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
  totalHashes?: number;
  hostname?: string;
  version?: string;
  ASICModel?: string;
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
const SEEN_CLOSEST_KEY = 'LOTTUP_SEEN_CLOSEST';
const MEMPOOL = 'https://mempool.space/api/v1';

/** Bitcoin network as the miner sees it (GET /api/lottup/network). */
interface INetwatch {
  enabled: boolean;
  known: boolean;
  error?: string;
  height?: number;
  difficulty?: { expectedChange: number; previousChange: number; remainingBlocks: number; retargetHeight: number; retargetTime: number };
  halving?: { height: number; blocksLeft: number; estimatedTime: number; subsidyAfter: number };
  lastSoloWin?: { height: number; pool: string; time: number; reward: number };
}

interface IAchievement {
  id: string;
  title: string;
  description: string;
  kind: 'best' | 'near' | 'uptime' | 'hashes' | 'flag';
  target: number;
  value: number;
  unlocked: number;   // unix time, 0 = not yet
}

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
  public closestCall?: { difficulty: number; time: number };
  public celebrate = false;
  private cheapWindow: ICheapWindow = { cheapStart: 1320, cheapEnd: 480 };

  public networkInfo = false;
  public prices?: IPrices;
  public adjustment?: IDifficultyAdjustment;
  public net?: INetwatch;
  public achievements: IAchievement[] = [];

  private destroy$ = new Subject<void>();
  private network$ = new Subject<void>();

  constructor(private http: HttpClient, private i18n: LottupI18nService) {
    this.http.get<any>('/api/lottup/settings').pipe(catchError(() => of(undefined))).subscribe(s => {
      if (!s) return;
      this.electricity = s.electricity;
      this.payout = s.payout;
      this.closestCall = s.closestCall?.difficulty > 0 ? s.closestCall : undefined;
      this.maybeCelebrate();
      this.cheapWindow = { cheapStart: s.schedule.cheapStart, cheapEnd: s.schedule.cheapEnd };
    });
    try { this.networkInfo = localStorage.getItem(NETWORK_INFO_KEY) === 'on'; } catch { }
    if (this.networkInfo) this.startNetworkInfo();

    timer(0, 60000).pipe(
      switchMap(() => forkJoin({
        net: this.http.get<INetwatch>('/api/lottup/network').pipe(catchError(() => of(undefined))),
        achievements: this.http.get<IAchievement[]>('/api/lottup/achievements').pipe(catchError(() => of([] as IAchievement[]))),
      })),
      takeUntil(this.destroy$)
    ).subscribe(({ net, achievements }) => {
      this.net = net;
      this.achievements = achievements || [];
    });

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
    // From the hashes actually done, not today's hashrate
    const hashes = this.info?.totalHashes ?? 0;
    if (hashes > 0 && this.hashesPerBlock > 0) return -Math.expm1(-hashes / this.hashesPerBlock);
    return this.chance(this.info?.totalUptimeSeconds ?? this.info?.uptimeSeconds ?? 0);
  }

  /** Lifetime hashes in "blocks worth of work". */
  get lifetimeTickets(): string {
    const hashes = this.info?.totalHashes ?? 0;
    return hashes > 0 ? this.bigNumber(hashes) : '0';
  }

  // ---- Closest call and celebration ----

  private maybeCelebrate() {
    if (!this.closestCall) return;
    let seen = 0;
    try { seen = Number(localStorage.getItem(SEEN_CLOSEST_KEY) || 0); } catch { }
    if (this.closestCall.time > seen) {
      this.celebrate = true;
      setTimeout(() => this.celebrate = false, 12000);
      try { localStorage.setItem(SEEN_CLOSEST_KEY, String(this.closestCall.time)); } catch { }
    }
  }

  // ---- Share card ----

  shareCard() {
    if (!this.info) return;
    const w = 1200, h = 630;
    const canvas = document.createElement('canvas');
    canvas.width = w;
    canvas.height = h;
    const c = canvas.getContext('2d');
    if (!c) return;

    const bg = '#0d0f14', orange = '#ff5a1f', text = '#e8e8ea', muted = '#8a8f98';
    c.fillStyle = bg;
    c.fillRect(0, 0, w, h);
    const grad = c.createLinearGradient(0, 0, w, 0);
    grad.addColorStop(0, orange);
    grad.addColorStop(1, '#ff9a3c');
    c.fillStyle = grad;
    c.fillRect(0, 0, w, 10);

    c.fillStyle = orange;
    c.font = 'bold 44px system-ui, sans-serif';
    c.fillText('Lottup AxeOS', 70, 100);
    c.fillStyle = muted;
    c.font = '26px system-ui, sans-serif';
    c.fillText(`${this.info.hostname ?? 'Bitaxe'} · ${this.info.ASICModel ?? ''} · solo mining`, 70, 145);

    const stats: [string, string][] = [
      ['Hashrate', this.hashrate((this.info.hashRate_1h || this.info.hashRate) * 1e9)],
      ['Best share ever', this.diff(this.info.bestDiff)],
      ['Odds of a block / year', `1 in ${this.oneIn(365.25 * 86400)}`],
      ['Hashes done', this.lifetimeTickets],
    ];
    stats.forEach(([label, value], i) => {
      const x = 70 + (i % 2) * 540, y = 250 + Math.floor(i / 2) * 170;
      c.fillStyle = muted;
      c.font = '26px system-ui, sans-serif';
      c.fillText(label, x, y);
      c.fillStyle = text;
      c.font = 'bold 60px system-ui, sans-serif';
      c.fillText(value, x, y + 68);
    });

    c.fillStyle = muted;
    c.font = '22px system-ui, sans-serif';
    const footer = this.info.blockFound > 0 ? `Blocks found: ${this.info.blockFound}!` : `Every hash is a lottery ticket.`;
    c.fillText(`${footer}   github.com/Lottup/lottup-axeos`, 70, h - 50);

    canvas.toBlob(blob => {
      if (!blob) return;
      const a = document.createElement('a');
      a.href = URL.createObjectURL(blob);
      a.download = `lottup-card-${new Date().toISOString().slice(0, 10)}.png`;
      a.click();
      URL.revokeObjectURL(a.href);
    }, 'image/png');
  }

  // ---- Lottup Wrapped: the year in one card ----
  // Shown in December and, for the year that just ended, in January.
  // Hashes, time and best share are the miner's all-time totals (AxeOS doesn't
  // keep them per year); achievements and the closest call are this year's.

  get wrappedYear(): number | null {
    const now = new Date();
    if (now.getMonth() === 11) return now.getFullYear();
    if (now.getMonth() === 0) return now.getFullYear() - 1;
    return null;
  }

  private inWrappedYear(unixSeconds: number): boolean {
    return !!unixSeconds && new Date(unixSeconds * 1000).getFullYear() === this.wrappedYear;
  }

  get wrappedAchievements(): IAchievement[] {
    return this.achievements.filter(a => this.inWrappedYear(a.unlocked)).sort((a, b) => b.unlocked - a.unlocked);
  }

  get wrappedClosest(): { difficulty: number; time: number } | undefined {
    return this.closestCall && this.inWrappedYear(this.closestCall.time) ? this.closestCall : undefined;
  }

  private get wrappedSeconds(): number {
    return this.info?.totalUptimeSeconds ?? this.info?.uptimeSeconds ?? 0;
  }

  /** Rough energy: today's power over the whole time mining. */
  get wrappedKwh(): number {
    return (this.info?.power ?? 0) * this.wrappedSeconds / 3.6e6;
  }

  get wrappedCost(): string {
    return this.hasPrices ? this.cost(this.wrappedSeconds) : '';
  }

  async wrappedImage() {
    const year = this.wrappedYear;
    if (!this.info || !year) return;
    const t = (s: string) => this.i18n.t(s);
    const w = 1080, h = 1350;   // 4:5, the shape Instagram and most feeds like
    const canvas = document.createElement('canvas');
    canvas.width = w;
    canvas.height = h;
    const c = canvas.getContext('2d');
    if (!c) return;

    const title = `'Space Grotesk', system-ui, sans-serif`, body = `Inter, system-ui, sans-serif`;
    try {
      await Promise.all([document.fonts.load(`bold 64px ${title}`), document.fonts.load(`28px ${body}`)]);
    } catch { }

    const bg = '#0d0f14', orange = '#ff5a1f', text = '#e8e8ea', muted = '#8a8f98';
    c.fillStyle = bg;
    c.fillRect(0, 0, w, h);
    const grad = c.createLinearGradient(0, 0, w, 0);
    grad.addColorStop(0, orange);
    grad.addColorStop(1, '#ff9a3c');
    c.fillStyle = grad;
    c.fillRect(0, 0, w, 12);

    c.fillStyle = orange;
    c.font = `bold 52px ${title}`;
    c.fillText('Lottup Wrapped', 80, 130);
    c.fillStyle = grad;
    c.font = `bold 190px ${title}`;
    c.fillText(String(year), 72, 320);
    c.fillStyle = muted;
    c.font = `28px ${body}`;
    c.fillText(`${this.info.hostname ?? 'Bitaxe'} · ${this.info.ASICModel ?? ''} · ${t('solo mining')}`, 80, 380);

    const rows: [string, string, string?][] = [
      [t('Hashes done'), t(this.lifetimeTickets), t('every one a lottery ticket')],
      [t('Time mining'), t(this.duration(this.wrappedSeconds))],
      [t('Best share ever'), this.diff(this.info.bestDiff), t(`1 in ${this.timesAway}`) + ' ' + t('of a block')],
    ];
    const closest = this.wrappedClosest;
    if (closest) rows.push([t('Closest call this year'), this.diff(closest.difficulty), new Intl.DateTimeFormat(this.i18n.lang === 'pt' ? 'pt-PT' : 'en-GB', { day: 'numeric', month: 'long' }).format(closest.time * 1000)]);
    else rows.push([t('Chance so far'), this.percent(this.lifetimeChance)]);
    const unlocked = this.wrappedAchievements;
    if (unlocked.length) rows.push([t('Achievements'), `${unlocked.length}`, unlocked.slice(0, 2).map(a => t(a.title)).join(' · ')]);
    if (this.wrappedKwh > 0) rows.push([t('Electricity'), `≈ ${Math.round(this.wrappedKwh)} kWh`, this.wrappedCost ? `≈ ${this.wrappedCost}` : undefined]);

    let y = 465;
    const step = rows.length > 5 ? 125 : 140;
    for (const [label, value, note] of rows) {
      c.fillStyle = muted;
      c.font = `28px ${body}`;
      c.fillText(label, 80, y);
      c.fillStyle = text;
      c.font = `bold 60px ${title}`;
      c.fillText(value, 80, y + 64);
      if (note) {
        const valueWidth = c.measureText(value).width;
        c.fillStyle = muted;
        c.font = `26px ${body}`;
        c.fillText(note, 80 + valueWidth + 24, y + 62, w - 160 - valueWidth - 24);
      }
      y += step;
    }

    c.fillStyle = muted;
    c.font = `22px ${body}`;
    c.fillText(t("All-time totals for this miner, except the closest call and achievements, which are this year's."), 80, h - 115, w - 160);
    c.fillStyle = text;
    c.font = `26px ${body}`;
    const footer = this.info.blockFound > 0 ? t(`Blocks found: ${this.info.blockFound}!`) : t('Every hash is a lottery ticket.');
    c.fillText(footer, 80, h - 65);
    c.fillStyle = orange;
    c.textAlign = 'right';
    c.fillText('github.com/Lottup/lottup-axeos', w - 80, h - 65);

    canvas.toBlob(blob => {
      if (!blob) return;
      const a = document.createElement('a');
      a.href = URL.createObjectURL(blob);
      a.download = `lottup-wrapped-${year}.png`;
      a.click();
      URL.revokeObjectURL(a.href);
    }, 'image/png');
  }

  diff(n: number): string {
    const units: [number, string][] = [[1e15, 'P'], [1e12, 'T'], [1e9, 'G'], [1e6, 'M'], [1e3, 'k']];
    for (const [v, s] of units) if (n >= v) return `${(n / v).toFixed(n / v >= 100 ? 0 : 1)}${s}`;
    return `${Math.round(n)}`;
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

  /** "1 in N" odds for a year with the network difficulty scaled by `factor`. */
  oneInYearAt(factor: number): string {
    if (!isFinite(this.expectedSeconds)) return '';
    const p = -Math.expm1(-365.25 * 86400 / (this.expectedSeconds * factor));
    return p > 0 ? this.bigNumber(1 / p) : '';
  }

  get unlockedCount(): number {
    return this.achievements.filter(a => a.unlocked).length;
  }

  /** 0..1 towards an achievement (log scale for the big numbers). */
  progress(a: IAchievement): number {
    if (a.unlocked) return 1;
    const v = a.value;
    let p = 0;
    if (a.kind === 'best' || a.kind === 'hashes') p = v > 1 ? Math.log10(v) / Math.log10(a.target) : 0;
    else if (a.kind === 'near') p = v > 1 ? Math.log10(a.target) / Math.log10(v) : 0;
    else if (a.kind === 'uptime') p = v / a.target;
    return Math.max(0, Math.min(1, p));
  }

  progressText(a: IAchievement): string {
    switch (a.kind) {
      case 'best': return `${this.shortDiff(a.value)} of ${this.shortDiff(a.target)}`;
      case 'near': return a.value > 0 ? `Closest so far: 1/${this.bigNumber(a.value)}` : 'No near miss yet';
      case 'uptime': return `${this.duration(a.value)} of ${this.duration(a.target)}`;
      case 'hashes': return `${this.shortDiff(a.value)} of ${this.shortDiff(a.target)}`;
      default: return '';
    }
  }

  icon(a: IAchievement): string {
    const byId: Record<string, string> = { tuned: 'pi-sliders-h', block: 'pi-trophy' };
    const byKind: Record<string, string> = { best: 'pi-star', near: 'pi-bolt', uptime: 'pi-clock', hashes: 'pi-microchip' };
    return byId[a.id] ?? byKind[a.kind] ?? 'pi-star';
  }

  /** 915 M, 1 G, 1.2 E: the suffixes AxeOS uses for difficulty. */
  shortDiff(n: number): string {
    const units = ['', ' k', ' M', ' G', ' T', ' P', ' E', ' Z'];
    let i = 0;
    while (n >= 1000 && i < units.length - 1) { n /= 1000; i++; }
    const digits = n >= 100 || i === 0 ? 0 : n >= 10 ? 1 : 2;
    return `${Number(n.toFixed(digits))}${units[i]}`;
  }

  bigNumber(n: number): string {
    if (!isFinite(n)) return '∞';
    const units = [
      { v: 1e18, s: ' quintillion' },
      { v: 1e15, s: ' quadrillion' },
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
