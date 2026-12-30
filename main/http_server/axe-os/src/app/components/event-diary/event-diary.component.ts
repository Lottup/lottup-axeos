import { Component, OnDestroy } from '@angular/core';
import { HttpClient } from '@angular/common/http';
import { Subject, catchError, of, switchMap, takeUntil, timer } from 'rxjs';

// Lottup AxeOS: what happened to the miner, so a gap in the history has a reason.

export interface IEvent {
  time: number;
  type: string;
  reason?: string;      // boot: why it started
  offSeconds?: number;  // boot: how long it was off, if long
  text?: string;        // updated: the new version; tuning: what autotune or Keep tuned did
  name?: string;        // setting: which one
  from?: string;        // setting: its value before and after; both empty for a secret
  to?: string;
}

const VALUE_ROOM = 23;  // longer values are cut off there

const BOOT: Record<string, string> = {
  power: 'Power came on',
  restart: 'Restarted on request, after an update or by itself',
  crash: 'Restarted after a crash',
  hung: 'Restarted because the firmware got stuck',
  brownout: 'Restarted because the supply voltage dropped',
  other: 'Started',
};

const TEXTS: Record<string, string> = {
  backupPool: 'Switched to the backup pool',
  mainPool: 'Back on the main pool',
  poolsDown: 'No pool could be reached, mining stopped',
  poolsUp: 'A pool can be reached again',
  paused: 'Mining paused',
  resumed: 'Mining resumed',
  overheated: 'Overheated, mining stopped',
  cooled: 'Cooled down',
  fault: 'Hardware fault, mining stopped',
  faultGone: 'Hardware fault gone',
  wifiDown: 'Wi-Fi connection lost',
  wifiUp: 'Wi-Fi connected again',
  lowHashrate: 'Hashrate too low, the watchdog restarted mining',
  noShares: 'No accepted shares, the watchdog restarted mining',
};

const BAD = ['poolsDown', 'overheated', 'fault', 'wifiDown', 'lowHashrate', 'noShares'];
const FIRST = 15;

@Component({
  selector: 'app-event-diary',
  templateUrl: './event-diary.component.html',
  standalone: false
})
export class EventDiaryComponent implements OnDestroy {
  public events?: IEvent[];
  public showAll = false;

  private destroy$ = new Subject<void>();

  constructor(private http: HttpClient) {
    timer(0, 60000).pipe(
      switchMap(() => this.http.get<{ events: IEvent[] }>('/api/lottup/events').pipe(catchError(() => of(undefined)))),
      takeUntil(this.destroy$)
    ).subscribe(r => { if (r) this.events = r.events; });
  }

  get shown(): IEvent[] {
    return this.showAll ? this.events ?? [] : (this.events ?? []).slice(0, FIRST);
  }

  describe(e: IEvent): string {
    if (e.type === 'boot') return BOOT[e.reason ?? ''] ?? BOOT['other'];
    if (e.type === 'updated') return `Now running ${e.text}`;
    if (e.type === 'tuning') return e.text ?? '';
    if (e.type === 'setting') {
      const value = (v?: string) => !v ? 'empty' : v.length >= VALUE_ROOM ? v + '…' : v;
      return e.from || e.to ? `Setting changed: ${e.name} from ${value(e.from)} to ${value(e.to)}` : `Setting changed: ${e.name}`;
    }
    return TEXTS[e.type] ?? e.type;
  }

  offFor(e: IEvent): string {
    const s = e.offSeconds ?? 0;
    if (!s) return '';
    if (s < 5400) return `Off for about ${Math.round(s / 60)} min`;
    if (s < 48 * 3600) return `Off for about ${Math.round(s / 3600)} h`;
    return `Off for about ${Math.round(s / 86400)} days`;
  }

  bad(e: IEvent): boolean {
    return BAD.includes(e.type) || ['crash', 'hung', 'brownout'].includes(e.reason ?? '');
  }

  ngOnDestroy() {
    this.destroy$.next();
    this.destroy$.complete();
  }
}
