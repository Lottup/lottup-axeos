import { Component, Input, OnChanges, OnDestroy } from '@angular/core';
import { HttpClient } from '@angular/common/http';
import { Subject, catchError, of, switchMap, takeUntil } from 'rxjs';

// Lottup AxeOS: how much of the time the miner was really hashing, and what
// the rest cost in lottery tickets (hashes).

export interface ILost {
  seconds?: number;            // how long the history goes back, at most what was asked for
  offSeconds: number;
  offTimes: number;
  longestOffSeconds: number;
  idleSeconds: number;         // on, but not hashing
  hashrate: number;            // GH/s while hashing
}

@Component({
  selector: 'app-lost-tickets',
  templateUrl: './lost-tickets.component.html',
  standalone: false
})
export class LostTicketsComponent implements OnChanges, OnDestroy {
  @Input() hours = 24;

  public lost?: ILost;

  private reload$ = new Subject<number>();
  private destroy$ = new Subject<void>();

  constructor(private http: HttpClient) {
    this.reload$.pipe(
      switchMap(hours => this.http.get<ILost>(`/api/lottup/history/lost?hours=${hours}`).pipe(catchError(() => of(undefined)))),
      takeUntil(this.destroy$)
    ).subscribe(l => this.lost = l?.seconds ? l : undefined);
  }

  ngOnChanges() {
    this.reload$.next(this.hours);
  }

  get lostSeconds(): number {
    return this.lost ? this.lost.offSeconds + this.lost.idleSeconds : 0;
  }

  /** Never rounded up to 100% when something was lost. */
  get percent(): string {
    const l = this.lost;
    if (!l?.seconds) return '';
    const p = Math.max(0, 100 * (1 - this.lostSeconds / l.seconds));
    return this.lostSeconds > 0 ? (Math.floor(p * 10) / 10).toFixed(1) : '100';
  }

  get lostHashes(): number {
    return this.lostSeconds * (this.lost?.hashrate ?? 0) * 1e9;
  }

  /** The history is shorter than the chosen range. */
  get partial(): boolean {
    return !!this.lost?.seconds && this.lost.seconds < this.hours * 3600 - 1800;
  }

  duration(seconds: number): string {
    if (seconds < 5400) return `${Math.round(seconds / 60)} min`;
    if (seconds < 48 * 3600) return `${Math.round(seconds / 3600)} h`;
    return `${+(seconds / 86400).toFixed(1)} days`;
  }

  hashes(n: number): string {
    const units: [number, string][] = [[1e21, 'ZH'], [1e18, 'EH'], [1e15, 'PH']];
    for (const [v, u] of units) if (n >= v) return `${(n / v).toFixed(1)} ${u}`;
    return `${(n / 1e12).toFixed(0)} TH`;
  }

  ngOnDestroy() {
    this.destroy$.next();
    this.destroy$.complete();
  }
}
