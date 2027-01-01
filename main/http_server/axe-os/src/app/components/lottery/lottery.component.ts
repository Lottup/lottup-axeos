import { Component, OnDestroy } from '@angular/core';
import { HttpClient } from '@angular/common/http';
import { Observable, Subject, catchError, forkJoin, map, of, switchMap, takeUntil, timeout, timer } from 'rxjs';
import { ICheapWindow, IElectricity, costOf, hasPrices, money } from 'src/app/services/lottup-electricity';
import { LottupI18nService } from 'src/app/services/lottup-i18n.service';
import { lottupLocale, lottupNumber } from 'src/app/pipes/lottup-number.pipe';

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
  macAddr?: string;
}

/** One miner on the network: this one, or one the Swarm page found. */
export interface ILotteryMiner {
  name: string;
  link?: string;         // not set for this miner
  online: boolean;
  hashrate: number;      // GH/s
  power: number;         // W
  bestDiff: number;
  bestSessionDiff: number;
  blockFound: number;
  totalHashes: number;
  uptimeSeconds: number;
  macAddr?: string;
  top: IScoreboardEntry[];
  achievements: IAchievement[];   // empty when its firmware has none
}

const SWARM_DATA = 'SWARM_DATA';   // written by the Swarm page
const SCOPE_KEY = 'LOTTUP_LOTTERY_SCOPE';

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
const TEAM_KEY = 'LOTTUP_TEAM_ACHIEVEMENTS';   // { id: unix time unlocked }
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
  kind: 'best' | 'near' | 'uptime' | 'hashes' | 'hashrate' | 'efficiency' | 'shares' | 'nights' | 'miners' | 'flag';
  target: number;
  value: number;
  unlocked: number;   // unix time, 0 = not yet
}

interface IScoreboardEntry {
  difficulty: number;
  ntime: number;
}

export interface ICandidate {
  time: number;                 // seconds since 1970
  hash: string;
  header: string;               // the 80 bytes that were hashed
  difficulty: number;
  networkDifficulty: number;
  pool: string;
  job: string;
  extranonce2: string;
  sent: number;                 // 1: handed to the pool connection
  answer: 'accepted' | 'rejected' | 'none';
  answerMatched: number;        // 1: the pool's answer names this share
  answerMs: number;
  reason: string;
}

@Component({
  selector: 'app-lottery',
  templateUrl: './lottery.component.html',
  standalone: false
})
export class LotteryComponent implements OnDestroy {
  public info?: IInfo;
  public others: ILotteryMiner[] = [];
  public scope: 'swarm' | 'this' = 'swarm';
  private ownTop: IScoreboardEntry[] = [];
  private teamUnlocked: Record<string, number> = {};
  public electricity?: IElectricity;
  public payout?: { state: string; detail: string };
  public closestCall?: { difficulty: number; time: number };
  public celebrate = false;
  private cheapWindow: ICheapWindow = { cheapStart: 1320, cheapEnd: 480 };

  public networkInfo = false;
  public prices?: IPrices;
  public adjustment?: IDifficultyAdjustment;
  public net?: INetwatch;
  private ownAchievements: IAchievement[] = [];
  /** Shares that met the network difficulty, with what the pool answered. Newest first. */
  public candidates: ICandidate[] = [];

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
    this.http.get<ICandidate[]>('/api/lottup/candidates').pipe(catchError(() => of([] as ICandidate[]))).subscribe(list => {
      this.candidates = Array.isArray(list) ? list : [];
    });
    try { if (localStorage.getItem(SCOPE_KEY) === 'this') this.scope = 'this'; } catch { }
    try { this.teamUnlocked = JSON.parse(localStorage.getItem(TEAM_KEY) || '{}') || {}; } catch { }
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
      this.ownAchievements = achievements || [];
    });

    timer(0, 10000).pipe(
      switchMap(() => forkJoin({
        info: this.http.get<IInfo>('/api/system/info').pipe(catchError(() => of(undefined))),
        top: this.http.get<IScoreboardEntry[]>('/api/system/scoreboard').pipe(catchError(() => of([] as IScoreboardEntry[]))),
      })),
      takeUntil(this.destroy$)
    ).subscribe(({ info, top }) => {
      if (info) this.info = info;
      this.ownTop = top || [];
      this.unlockTeam();
    });

    timer(0, 30000).pipe(
      switchMap(() => this.loadOthers()),
      takeUntil(this.destroy$)
    ).subscribe(others => {
      this.others = others;
      this.unlockTeam();
    });
  }

  // ---- The other miners on the network ----

  private loadOthers(): Observable<ILotteryMiner[]> {
    let devices: any[] = [];
    try { devices = JSON.parse(localStorage.getItem(SWARM_DATA) || '[]') || []; } catch { }
    const known = devices.filter(d => d?.connectionAddress && d.connectionAddress !== window.location.hostname);
    if (!known.length) return of([]);
    return forkJoin(known.map(device => {
      const url = `http://${device.connectionAddress}`;
      return forkJoin({
        info: this.http.get<any>(`${url}/api/system/info`).pipe(timeout(8000), catchError(() => of(undefined))),
        top: this.http.get<IScoreboardEntry[]>(`${url}/api/system/scoreboard`).pipe(timeout(8000), catchError(() => of([] as IScoreboardEntry[]))),
        achievements: this.http.get<IAchievement[]>(`${url}/api/lottup/achievements`).pipe(timeout(8000), catchError(() => of([] as IAchievement[]))),
      }).pipe(map(({ info, top, achievements }) =>
        this.toMiner(info ?? device, !!info, Array.isArray(top) ? top : [], Array.isArray(achievements) ? achievements : [], url)));
    }));
  }

  private toMiner(info: any, online: boolean, top: IScoreboardEntry[], achievements: IAchievement[], link?: string): ILotteryMiner {
    return {
      name: String(info.hostname || info.displayName || info.connectionAddress || link || '').replace(/\.local$/i, ''),
      link,
      online,
      hashrate: online ? info.hashRate_1h || info.hashRate || info.hashRate_10m || 0 : 0,
      power: online ? info.power || 0 : 0,
      bestDiff: this.parseDiff(info.bestDiff),
      bestSessionDiff: this.parseDiff(info.bestSessionDiff),
      blockFound: Number(info.blockFound) || 0,
      totalHashes: info.totalHashes || 0,
      uptimeSeconds: info.totalUptimeSeconds ?? info.uptimeSeconds ?? 0,
      macAddr: info.macAddr,
      top,
      achievements,
    };
  }

  /** Some firmwares send "4.29G" instead of a number. */
  private parseDiff(value: unknown): number {
    if (typeof value === 'number') return value;
    const m = /^\s*([\d.]+)\s*([kMGTPE]?)/i.exec(String(value ?? ''));
    if (!m) return 0;
    return parseFloat(m[1]) * 1000 ** ['', 'K', 'M', 'G', 'T', 'P', 'E'].indexOf(m[2].toUpperCase());
  }

  /** This miner first, then the others. */
  get miners(): ILotteryMiner[] {
    if (!this.info) return [];
    const own = this.toMiner(this.info, true, this.ownTop, this.ownAchievements);
    const seen = new Set<string | undefined>([own.macAddr]);
    const others = this.others.filter(m => {
      if (!m.macAddr) return true;
      if (seen.has(m.macAddr)) return false;   // this miner, or one listed twice
      seen.add(m.macAddr);
      return true;
    });
    return [own, ...others];
  }

  get hasSwarm(): boolean {
    return this.miners.length > 1;
  }

  /** The miners the numbers on this page are about. */
  get selected(): ILotteryMiner[] {
    return this.scope === 'swarm' ? this.miners : this.miners.slice(0, 1);
  }

  setScope(scope: 'swarm' | 'this') {
    this.scope = scope;
    try { localStorage.setItem(SCOPE_KEY, scope); } catch { }
  }

  private sum(pick: (m: ILotteryMiner) => number): number {
    return this.selected.reduce((total, m) => total + pick(m), 0);
  }

  get power(): number { return this.sum(m => m.power); }
  get blocksFound(): number { return this.sum(m => m.blockFound); }
  get totalHashes(): number { return this.sum(m => m.totalHashes); }
  /** How long you've been mining: the longest uptime, not the sum. */
  get timeMining(): number { return Math.max(0, ...this.selected.map(m => m.uptimeSeconds)); }
  get bestDiff(): number { return Math.max(0, ...this.selected.map(m => m.bestDiff)); }
  get bestSessionDiff(): number { return Math.max(0, ...this.selected.map(m => m.bestSessionDiff)); }

  get bestMiner(): string {
    return this.selected.find(m => m.bestDiff === this.bestDiff)?.name ?? '';
  }

  /** Best shares of the selected miners together. */
  get top(): (IScoreboardEntry & { miner: string })[] {
    return this.selected.flatMap(m => m.top.map(s => ({ ...s, miner: m.name })))
      .sort((a, b) => b.difficulty - a.difficulty).slice(0, this.selected.length > 1 ? 10 : 5);
  }

  /** Each achievement once: from the miner that earned it first, or else the one closest to it. */
  get achievements(): (IAchievement & { miner: string })[] {
    const best = new Map<string, IAchievement & { miner: string }>();
    for (const m of this.selected) {
      for (const a of m.achievements) {
        const b = best.get(a.id);
        const better = !b || (a.unlocked && b.unlocked ? a.unlocked < b.unlocked : this.progress(a) > this.progress(b));
        if (better) best.set(a.id, { ...a, miner: m.name });
      }
    }
    return [...best.values()];
  }

  /** "1 in N" for a year, for one miner. */
  oneInYearFor(m: ILotteryMiner): string {
    if (!m.hashrate || !this.hashesPerBlock) return '-';
    return `1 in ${this.bigNumber(1 / -Math.expm1(-365.25 * 86400 * m.hashrate * 1e9 / this.hashesPerBlock))}`;
  }

  /** Hashes needed on average to find a block. */
  private get hashesPerBlock(): number {
    return (this.info?.networkDifficulty ?? 0) * 2 ** 32;
  }

  get hashesPerSecond(): number {
    return this.sum(m => m.hashrate) * 1e9;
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
    return this.info?.networkDifficulty ? this.bestDiff / this.info.networkDifficulty : 0;
  }

  get timesAway(): string {
    const r = this.bestVsNetwork;
    return r > 0 ? lottupNumber(Math.round(1 / r)) : '∞';
  }

  get lifetimeChance(): number {
    // From the hashes actually done, not today's hashrate
    const hashes = this.totalHashes;
    if (hashes > 0 && this.hashesPerBlock > 0) return -Math.expm1(-hashes / this.hashesPerBlock);
    return this.hashesPerBlock > 0 ? -Math.expm1(-this.sum(m => m.hashrate * 1e9 * m.uptimeSeconds) / this.hashesPerBlock) : 0;
  }

  /** Lifetime hashes in "blocks worth of work". */
  get lifetimeTickets(): string {
    const hashes = this.totalHashes;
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
    c.fillText(this.selected.length > 1
      ? `${this.selected.length} miners · solo mining`
      : `${this.info.hostname ?? 'Bitaxe'} · ${this.info.ASICModel ?? ''} · solo mining`, 70, 145);

    const stats: [string, string][] = [
      ['Hashrate', this.hashrate(this.hashesPerSecond)],
      ['Best share ever', this.diff(this.bestDiff)],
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
    const footer = this.blocksFound > 0 ? `Blocks found: ${this.blocksFound}!` : `Every hash is a lottery ticket.`;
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
  // Follows the "All my miners / Only this miner" choice.
  // Hashes, time and best share are all-time totals (AxeOS doesn't
  // keep them per year); achievements and the closest call are this
  // year's, and the closest call is always this miner's own.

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

  /** Rough energy: each miner's power today over its own time mining. */
  get wrappedKwh(): number {
    return this.sum(m => m.power * m.uptimeSeconds) / 3.6e6;
  }

  get wrappedCost(): string {
    const e = this.electricity;
    if (!this.hasPrices || !e) return '';
    return money(this.sum(m => costOf(m.power, m.uptimeSeconds, e, this.cheapWindow)), e.currency);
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
    const several = this.selected.length > 1;
    const host = this.info.hostname ?? 'Bitaxe';
    c.fillText(several
      ? `${t(`${this.selected.length} miners`)} · ${t('solo mining')}`
      : `${host} · ${this.info.ASICModel ?? ''} · ${t('solo mining')}`, 80, 380);

    const rows: [string, string, string?][] = [
      [t('Hashes done'), t(this.lifetimeTickets), t('every one a lottery ticket')],
      [t('Time mining'), t(this.duration(this.timeMining))],
      [t('Best share ever'), this.diff(this.bestDiff), t(`1 in ${this.timesAway}`) + ' ' + t('of a block')],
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
    c.fillText(several
      ? t(`All-time totals for all miners, except achievements (this year) and the closest call (this year, ${host} only).`)
      : t("All-time totals for this miner, except the closest call and achievements, which are this year's."), 80, h - 115, w - 160);
    c.fillStyle = text;
    c.font = `26px ${body}`;
    const footer = this.blocksFound > 0 ? t(`Blocks found: ${this.blocksFound}!`) : t('Every hash is a lottery ticket.');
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
    return money(costOf(this.power, seconds, this.electricity, this.cheapWindow), this.electricity.currency);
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
    return value.toLocaleString(lottupLocale(), { style: 'currency', currency: this.fiat, maximumFractionDigits: value >= 1000 ? 0 : 2 });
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

  /** Achievements of all the miners together. Only this browser sees them all, so it keeps the dates. */
  get teamAchievements(): IAchievement[] {
    const miners = this.miners;
    const total = (pick: (m: ILotteryMiner) => number) => miners.reduce((t, m) => t + pick(m), 0);
    const list: Omit<IAchievement, 'unlocked'>[] = [
      { id: 'team3', title: 'Team player', description: '3 miners online at once', kind: 'miners', target: 3, value: total(m => m.online ? 1 : 0) },
      { id: 'team10t', title: 'Mining farm', description: '10 TH/s together', kind: 'hashrate', target: 1e4, value: total(m => m.hashrate) },
      { id: 'team100e', title: 'Teamwork', description: '100 EH of work done together', kind: 'hashes', target: 1e20, value: total(m => m.totalHashes) },
    ];
    return list.map(a => ({ ...a, unlocked: this.teamUnlocked[a.id] ?? 0 }));
  }

  get teamUnlockedCount(): number {
    return this.teamAchievements.filter(a => a.unlocked).length;
  }

  private unlockTeam() {
    if (!this.hasSwarm) return;
    const reached = this.teamAchievements.filter(a => !a.unlocked && a.value >= a.target);
    if (!reached.length) return;
    reached.forEach(a => this.teamUnlocked[a.id] = Math.floor(Date.now() / 1000));
    try { localStorage.setItem(TEAM_KEY, JSON.stringify(this.teamUnlocked)); } catch { }
  }

  /** 0..1 towards an achievement (log scale for shares, they're luck). */
  progress(a: IAchievement): number {
    if (a.unlocked) return 1;
    const v = a.value;
    let p = 0;
    if (a.kind === 'best') p = v > 1 ? Math.log10(v) / Math.log10(a.target) : 0;
    else if (a.kind === 'near') p = v > 1 ? Math.log10(a.target) / Math.log10(v) : 0;
    else if (a.kind === 'efficiency') p = v > 0 ? a.target / v : 0;
    else p = v / a.target;
    return Math.max(0, Math.min(1, p));
  }

  progressText(a: IAchievement): string {
    switch (a.kind) {
      case 'best': return `${this.shortDiff(a.value)} of ${this.shortDiff(a.target)}`;
      case 'near': return a.value > 0 ? `Closest so far: 1/${lottupNumber(Math.round(a.value))}` : 'No near miss yet';
      case 'uptime': return `${this.duration(a.value)} of ${this.duration(a.target)}`;
      case 'hashes': return `${this.shortDiff(a.value)} of ${this.shortDiff(a.target)}`;
      case 'hashrate': return a.value <= 0 ? 'No full hour yet' : `${this.hashrate(a.value * 1e9)} of ${this.hashrate(a.target * 1e9)}`;
      case 'efficiency': return a.value > 0 ? `Best hour since the restart: ${a.value.toFixed(1)} J/TH` : 'No full hour yet';
      case 'shares': return `${lottupNumber(a.value)} of ${lottupNumber(a.target)}`;
      case 'nights': return `${a.value} of ${a.target} nights`;
      case 'miners': return `${a.value} of ${a.target} miners`;
      default: return '';
    }
  }

  icon(a: IAchievement): string {
    const byId: Record<string, string> = { tuned: 'pi-sliders-h', halving: 'pi-calendar', block: 'pi-trophy' };
    const byKind: Record<string, string> = { best: 'pi-star', near: 'pi-bolt', uptime: 'pi-clock', hashes: 'pi-microchip',
      hashrate: 'pi-gauge', efficiency: 'pi-bullseye', shares: 'pi-check-circle', nights: 'pi-moon', miners: 'pi-users' };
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
