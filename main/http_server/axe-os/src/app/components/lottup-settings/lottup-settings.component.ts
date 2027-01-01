import { Component, OnDestroy } from '@angular/core';
import { HttpClient, HttpErrorResponse } from '@angular/common/http';
import { Observable, Subject, catchError, concatMap, from, map, of, switchMap, takeUntil, timer } from 'rxjs';
import { ToastrService } from 'ngx-toastr';
import { IElectricity } from 'src/app/services/lottup-electricity';
import { lottupLocale } from 'src/app/pipes/lottup-number.pipe';
import { screenOnMessage } from '../edit/edit.component';

// Lottup AxeOS: alerts, tariff schedule and the payout lock.

interface IPoolTest {
  host: string;
  port: number;
  fee?: string;
  solo: boolean;
  configured: boolean;
  own: boolean;
  connectMs?: number;
  ms?: number;        // time until the pool answered
  error?: string;
  tested?: boolean;
}

interface ITelegramMember {
  id: string;
  name: string;
  username: string;
  admin: boolean;
}

interface ILottupSettings {
  hasPassword: boolean;
  unlocked: boolean;
  unlockSecondsLeft: number;
  alerts: {
    ntfyUrl: string;
    telegramToken: string;
    telegramChatId: string;
    telegramCommands?: boolean;
    telegramAllowed?: string;
    language?: string;
    onBlock: boolean;
    onBestShare: boolean;
    shareDiff: number;
    onOverheat: boolean;
    onPoolDown: boolean;
    onPayoutChange: boolean;
    onAutotune: boolean;
    onRestart?: boolean;
    nearMiss: number;
  };
  schedule: {
    enabled: boolean;
    cheapStart: number;
    cheapEnd: number;
    cheapFrequency: number;
    cheapVoltage: number;
    peakFrequency: number;
    peakVoltage: number;
    timezone: string;
    active: 'cheap' | 'peak' | 'none';
    localTime?: string;
  };
  electricity: IElectricity;
  summary: { enabled: boolean; time: number };
  payout: { enabled: boolean; minPercent: number; pauseOnFail: boolean; state: string; detail: string; pool: string };
  health: { enabled: boolean; lastEvent: string; cooling: { ready: boolean; effortVsBest: number; averageFan: number } };
  quiet: { enabled: boolean; fanCap: number; scheduled: boolean; start: number; end: number; active: boolean; lastEvent: string };
  network: { enabled: boolean; soloAlerts: boolean; dateAlerts: boolean };
  achievements: { alerts: boolean };
  screen: { nightOff: boolean; start: number; end: number; offNow: boolean };
  poolAdvisor?: { ownServer: string };
  watchdog: {
    enabled: boolean;
    percent: number;
    minutes: number;
    restartMining: boolean;
    lastEvent: string;
  };
}

@Component({
  selector: 'app-lottup-settings',
  templateUrl: './lottup-settings.component.html',
  standalone: false
})
export class LottupSettingsComponent implements OnDestroy {
  public settings?: ILottupSettings;
  public alerts?: ILottupSettings['alerts'];
  public schedule?: ILottupSettings['schedule'];
  public watchdog?: ILottupSettings['watchdog'];
  public electricity?: IElectricity;
  public summaryEnabled = true;
  public summaryTime = '09:00';
  public quiet?: ILottupSettings['quiet'];
  public payout?: ILottupSettings['payout'];
  public healthEnabled = true;
  public poolTest?: IPoolTest[];
  public ownServer = '';
  public testingPools = false;
  public quietStart = '22:00';
  public quietEnd = '07:00';
  public cheapStart = '22:00';
  public cheapEnd = '08:00';
  public shareDiffText = '';
  public network?: ILottupSettings['network'];
  public achievementAlerts = true;
  public screenNightOff = false;
  public screenStart = '23:00';
  public screenEnd = '08:00';

  public members?: ITelegramMember[];
  public membersError = '';
  public readingMembers = false;
  public unlockPassword = '';
  public newPassword = '';
  public busy = false;
  public restored = false;

  private destroy$ = new Subject<void>();

  constructor(private http: HttpClient, private toastr: ToastrService) {
    this.load();
    // Keep the lock countdown fresh without overwriting the forms.
    timer(15000, 15000).pipe(
      switchMap(() => this.http.get<ILottupSettings>('/api/lottup/settings').pipe(catchError(() => of(undefined)))),
      takeUntil(this.destroy$)
    ).subscribe(s => {
      if (!s || !this.settings) return;
      this.settings.unlocked = s.unlocked;
      this.settings.unlockSecondsLeft = s.unlockSecondsLeft;
      this.settings.hasPassword = s.hasPassword;
      this.settings.schedule.active = s.schedule.active;
      this.settings.watchdog.lastEvent = s.watchdog.lastEvent;
      this.settings.quiet.active = s.quiet.active;
      this.settings.payout = s.payout;
      this.settings.health.lastEvent = s.health.lastEvent;
      this.settings.quiet.lastEvent = s.quiet.lastEvent;
      this.settings.schedule.localTime = s.schedule.localTime;
    });
  }

  private load() {
    this.http.get<ILottupSettings>('/api/lottup/settings').subscribe(s => this.setSettings(s));
  }

  private setSettings(s: ILottupSettings) {
    this.settings = s;
    this.alerts = { ...s.alerts };
    this.schedule = { ...s.schedule };
    this.watchdog = { ...s.watchdog };
    this.electricity = { ...s.electricity };
    this.summaryEnabled = s.summary.enabled;
    this.summaryTime = this.toTime(s.summary.time);
    this.quiet = { ...s.quiet };
    this.payout = { ...s.payout };
    this.healthEnabled = s.health.enabled;
    this.network = s.network ? { ...s.network } : undefined;
    this.achievementAlerts = s.achievements?.alerts ?? true;
    this.ownServer = s.poolAdvisor?.ownServer ?? '';
    if (s.screen) {
      this.screenNightOff = s.screen.nightOff;
      this.screenStart = this.toTime(s.screen.start);
      this.screenEnd = this.toTime(s.screen.end);
    }
    this.quietStart = this.toTime(s.quiet.start);
    this.quietEnd = this.toTime(s.quiet.end);
    this.cheapStart = this.toTime(s.schedule.cheapStart);
    this.cheapEnd = this.toTime(s.schedule.cheapEnd);
    this.shareDiffText = s.alerts.shareDiff ? this.formatDiff(s.alerts.shareDiff) : '';
  }

  get locked(): boolean {
    return !!this.settings && !this.settings.unlocked;
  }

  toTime(minutes: number): string {
    return `${Math.floor(minutes / 60).toString().padStart(2, '0')}:${(minutes % 60).toString().padStart(2, '0')}`;
  }

  fromTime(text: string): number {
    const [h, m] = text.split(':').map(Number);
    return (h || 0) * 60 + (m || 0);
  }

  formatDiff(n: number): string {
    const units: [number, string][] = [[1e12, 'T'], [1e9, 'G'], [1e6, 'M'], [1e3, 'k']];
    for (const [v, s] of units) if (n >= v) return `${+(n / v).toFixed(2)}${s}`;
    return `${n}`;
  }

  /** Accepts "1.5G", "500M", "2000000". Returns null if it can't be read. */
  parseDiff(text: string): number | null {
    const m = text.trim().match(/^([\d.]+)\s*([kKmMgGtT]?)$/);
    if (!text.trim()) return 0;
    if (!m) return null;
    const mult: Record<string, number> = { '': 1, k: 1e3, m: 1e6, g: 1e9, t: 1e12 };
    return parseFloat(m[1]) * mult[m[2].toLowerCase()];
  }

  private handleError(err: HttpErrorResponse, fallback: string) {
    this.busy = false;
    this.toastr.error(typeof err.error === 'string' && err.error ? err.error : fallback);
  }

  save() {
    if (!this.alerts || !this.schedule || !this.watchdog || !this.electricity) return;
    const shareDiff = this.parseDiff(this.shareDiffText);
    if (shareDiff === null) {
      this.toastr.error('Share alert: use a number like 500M or 1.5G');
      return;
    }
    this.busy = true;
    this.http.post<ILottupSettings>('/api/lottup/settings', {
      alerts: { ...this.alerts, shareDiff },
      watchdog: this.watchdog,
      summary: { enabled: this.summaryEnabled, time: this.fromTime(this.summaryTime) },
      payout: this.payout ? { enabled: this.payout.enabled, minPercent: Number(this.payout.minPercent), pauseOnFail: this.payout.pauseOnFail } : undefined,
      health: { enabled: this.healthEnabled },
      network: this.network,
      achievements: { alerts: this.achievementAlerts },
      poolAdvisor: { ownServer: this.ownServer.trim() },
      screen: { nightOff: this.screenNightOff, start: this.fromTime(this.screenStart), end: this.fromTime(this.screenEnd) },
      quiet: this.quiet ? {
        enabled: this.quiet.enabled,
        fanCap: Number(this.quiet.fanCap),
        scheduled: this.quiet.scheduled,
        start: this.fromTime(this.quietStart),
        end: this.fromTime(this.quietEnd),
      } : undefined,
      electricity: {
        price: Number(this.electricity.price) || 0,
        cheapPrice: Number(this.electricity.cheapPrice) || 0,
        currency: this.electricity.currency,
      },
      schedule: {
        ...this.schedule,
        cheapStart: this.fromTime(this.cheapStart),
        cheapEnd: this.fromTime(this.cheapEnd),
      },
    }).subscribe({
      next: s => { this.busy = false; this.setSettings(s); this.toastr.success('Saved'); },
      error: err => this.handleError(err, 'Could not save'),
    });
  }

  wakeScreen() {
    this.http.post<{ seconds: number }>('/api/lottup/screen/wake', {}).subscribe({
      next: r => this.toastr.success(screenOnMessage(r.seconds)),
      error: () => this.toastr.error('Could not wake the screen'),
    });
  }

  sleepScreen() {
    this.http.post('/api/lottup/screen/sleep', {}).subscribe({
      next: () => this.toastr.success('Screen off until you wake it or press BOOT'),
      error: () => this.toastr.error('Could not turn the screen off'),
    });
  }

  private get allowedIds(): string[] {
    return (this.alerts?.telegramAllowed ?? '').split(/[^0-9]+/).filter(id => id);
  }

  isAllowed(id: string): boolean {
    return this.allowedIds.includes(id);
  }

  toggleAllowed(id: string) {
    if (!this.alerts) return;
    const ids = this.allowedIds;
    this.alerts.telegramAllowed = (ids.includes(id) ? ids.filter(i => i !== id) : [...ids, id]).join(', ');
  }

  memberLabel(m: ITelegramMember): string {
    const name = m.name || (m.username ? '@' + m.username : '');
    return name ? `${name} (${m.id})` : m.id;
  }

  /** Saves the bot and the chat as typed, so the miner can ask Telegram who is in it. */
  readMembers() {
    if (!this.alerts) return;
    this.readingMembers = true;
    this.membersError = '';
    const done = () => this.readingMembers = false;
    this.http.post<ILottupSettings>('/api/lottup/settings', {
      alerts: { telegramToken: this.alerts.telegramToken, telegramChatId: this.alerts.telegramChatId },
    }).pipe(
      switchMap(() => this.http.get<{ members: ITelegramMember[]; error?: string }>('/api/lottup/telegram/members')),
    ).subscribe({
      next: r => { done(); this.members = r.members ?? []; this.membersError = r.error ?? ''; },
      error: err => { done(); this.handleError(err, 'Could not read the members'); },
    });
  }

  testAlert() {
    this.busy = true;
    this.http.post('/api/lottup/alerts/test', {}).subscribe({
      next: () => { this.busy = false; this.toastr.success('Test alert sent, check your phone'); },
      error: err => this.handleError(err, 'Could not send the test alert'),
    });
  }

  downloadBackup() {
    this.http.get('/api/lottup/backup', { responseType: 'blob' }).subscribe({
      next: blob => {
        const a = document.createElement('a');
        a.href = URL.createObjectURL(blob);
        a.download = `lottup-backup-${new Date().toISOString().slice(0, 10)}.json`;
        a.click();
        URL.revokeObjectURL(a.href);
      },
      error: err => this.handleError(err, 'Could not download the backup'),
    });
  }

  restoreBackup(event: Event) {
    const input = event.target as HTMLInputElement;
    const file = input.files?.[0];
    input.value = '';
    if (!file) return;

    file.text().then(text => {
      let backup: any;
      try { backup = JSON.parse(text); } catch { backup = null; }
      if (!backup || backup.lottupBackup !== 1 || !backup.settings) {
        this.toastr.error("That file isn't a Lottup AxeOS backup");
        return;
      }
      if (!confirm(`Restore the backup from ${backup.created ? new Date(backup.created * 1000).toLocaleString(lottupLocale(), { dateStyle: 'medium', timeStyle: 'short' }) : 'this file'}? Your current settings will be replaced.`)) return;

      // Wi-Fi isn't restored: the backup has no Wi-Fi password, and another network's
      // name could leave the miner unable to connect.
      const { ssid, wifiPass, ...settings } = backup.settings;
      this.busy = true;
      this.http.patch('/api/system', settings).pipe(
        switchMap(() => this.http.post<ILottupSettings>('/api/lottup/settings', backup.lottup ?? {})),
        switchMap(() => this.http.post('/api/autotune', { action: 'keepTuned', enabled: !!backup.keepTuned })),
      ).subscribe({
        next: () => {
          this.busy = false;
          this.load();
          this.restored = true;
          this.toastr.success('Backup restored. Restart the miner to apply everything.');
        },
        error: err => this.handleError(err, 'Could not restore the backup'),
      });
    });
  }

  restart() {
    this.http.post('/api/system/restart', {}).subscribe({
      next: () => this.toastr.info('Restarting'),
      error: () => this.toastr.info('Restarting'),
    });
  }

  /** One server at a time, so the times don't disturb each other and the page stays responsive. */
  testPools() {
    this.testingPools = true;
    const own = this.ownServer.trim();
    const saved = this.settings?.poolAdvisor?.ownServer ?? '';
    const save$: Observable<ILottupSettings | undefined> = own === saved ? of(undefined) : this.http.post<ILottupSettings>('/api/lottup/settings', { poolAdvisor: { ownServer: own } });
    save$.pipe(
      switchMap(s => {
        if (s && this.settings) {
          this.settings.poolAdvisor = s.poolAdvisor;
          this.ownServer = s.poolAdvisor?.ownServer ?? own;
        }
        return this.http.get<{ pools: IPoolTest[] }>('/api/lottup/pools');
      }),
      switchMap(({ pools }) => {
        this.poolTest = pools;
        return from(pools);
      }),
      concatMap(p => this.http.post<IPoolTest>('/api/lottup/pools/test', { host: p.host, port: p.port }).pipe(
        catchError(() => of({ ...p, error: 'not tested' })),
        map(r => ({ ...r, tested: true })),
      )),
      takeUntil(this.destroy$),
    ).subscribe({
      next: r => {
        // Answered (fastest first), then the ones still to test, then the rest
        const rank = (p: IPoolTest) => p.ms ?? (p.tested ? 1e9 : 1e8);
        this.poolTest = this.poolTest!
          .map(p => p.host === r.host && p.port === r.port ? r : p)
          .sort((a, b) => rank(a) - rank(b));
      },
      error: err => { this.testingPools = false; this.handleError(err, 'Could not test the pools'); },
      complete: () => this.testingPools = false,
    });
  }

  get poolsTested(): number {
    return this.poolTest?.filter(p => p.tested).length ?? 0;
  }

  /** The fastest public solo pool. Your own server has its own label. */
  get fastestPool(): IPoolTest | undefined {
    return this.testingPools ? undefined : this.poolTest?.find(p => p.solo && !p.own && p.ms !== undefined);
  }

  resetCooling() {
    this.http.post<ILottupSettings>('/api/lottup/cooling/reset', {}).subscribe({
      next: s => { if (this.settings) this.settings.health = s.health; this.toastr.success('Cooling baseline reset'); },
      error: err => this.handleError(err, 'Could not reset'),
    });
  }

  testWatchdog() {
    this.busy = true;
    this.http.post<ILottupSettings>('/api/lottup/watchdog/test', {}).subscribe({
      next: s => {
        this.busy = false;
        if (this.settings) this.settings.watchdog.lastEvent = s.watchdog.lastEvent;
        this.toastr.success('Watchdog test sent');
      },
      error: err => this.handleError(err, 'Could not run the watchdog test'),
    });
  }

  testSummary() {
    this.busy = true;
    this.http.post('/api/lottup/summary/test', {}).subscribe({
      next: () => { this.busy = false; this.toastr.success('Summary sent, check your phone'); },
      error: err => this.handleError(err, 'Could not send the summary'),
    });
  }

  useCurrent(which: 'cheap' | 'peak') {
    this.http.get<any>('/api/system/info').subscribe(info => {
      if (!this.schedule) return;
      if (which === 'cheap') {
        this.schedule.cheapFrequency = Math.round(info.frequency);
        this.schedule.cheapVoltage = info.coreVoltage;
      } else {
        this.schedule.peakFrequency = Math.round(info.frequency);
        this.schedule.peakVoltage = info.coreVoltage;
      }
    });
  }

  unlock() {
    this.busy = true;
    this.http.post<ILottupSettings>('/api/lottup/unlock', { password: this.unlockPassword }).subscribe({
      next: s => { this.busy = false; this.unlockPassword = ''; this.setSettings(s); this.toastr.success('Unlocked for 10 minutes'); },
      error: err => this.handleError(err, 'Wrong password'),
    });
  }

  lock() {
    this.http.post<ILottupSettings>('/api/lottup/lock', {}).subscribe(s => {
      if (this.settings) {
        this.settings.unlocked = s.unlocked;
        this.settings.unlockSecondsLeft = s.unlockSecondsLeft;
      }
      this.toastr.info('Locked');
    });
  }

  setPassword(remove = false) {
    this.busy = true;
    this.http.post<ILottupSettings>('/api/lottup/password', { password: remove ? '' : this.newPassword }).subscribe({
      next: s => {
        this.busy = false;
        this.newPassword = '';
        if (this.settings) {
          this.settings.hasPassword = s.hasPassword;
          this.settings.unlocked = s.unlocked;
          this.settings.unlockSecondsLeft = s.unlockSecondsLeft;
        }
        this.toastr.success(remove ? 'Password removed' : 'Password set');
      },
      error: err => this.handleError(err, 'Could not change the password'),
    });
  }

  minutes(seconds: number): number {
    return Math.ceil(seconds / 60);
  }

  ngOnDestroy() {
    this.destroy$.next();
    this.destroy$.complete();
  }
}
