import { Component, Input, OnChanges, OnDestroy } from '@angular/core';
import { HttpClient } from '@angular/common/http';
import { Subject, catchError, forkJoin, of, switchMap, takeUntil, timeout, timer } from 'rxjs';

// Lottup AxeOS: what autotune and Keep tuned changed on every miner of the
// Swarm, newest first. Each miner keeps these in its own diary.

export interface ITuningMiner {
  connectionAddress: string;
  displayName?: string;
  hostname?: string;
  address?: string;
}

export interface ITuningRow {
  time: number;
  miner: string;
  text: string;
}

const EVERY_MS = 5 * 60000;
const FIRST = 20;

@Component({
  selector: 'app-swarm-tuning',
  templateUrl: './swarm-tuning.component.html',
  standalone: false
})
export class SwarmTuningComponent implements OnChanges, OnDestroy {
  @Input() miners: ITuningMiner[] = [];

  public rows?: ITuningRow[];
  public showAll = false;

  private addresses = '';
  private reload$ = new Subject<void>();
  private destroy$ = new Subject<void>();

  constructor(private http: HttpClient) {
    this.reload$.pipe(
      switchMap(() => timer(0, EVERY_MS)),
      switchMap(() => {
        const miners = this.miners.filter(m => m.connectionAddress);
        if (!miners.length) return of([] as ITuningRow[][]);
        return forkJoin(miners.map(m =>
          this.http.get<{ events: { time: number; type: string; text?: string }[] }>(`http://${m.connectionAddress}/api/lottup/events`).pipe(
            timeout(5000),
            catchError(() => of({ events: [] })),
            switchMap(r => of((r?.events ?? []).filter(e => e.type === 'tuning' && e.text)
              .map(e => ({ time: e.time, miner: this.name(m), text: e.text! })))),
          )));
      }),
      takeUntil(this.destroy$),
    ).subscribe(lists => this.rows = lists.flat().sort((a, b) => b.time - a.time));
  }

  ngOnChanges() {
    const addresses = this.miners.map(m => m.connectionAddress).join(',');
    if (addresses === this.addresses) return;
    this.addresses = addresses;
    this.reload$.next();
  }

  get shown(): ITuningRow[] {
    return this.showAll ? this.rows ?? [] : (this.rows ?? []).slice(0, FIRST);
  }

  private name(m: ITuningMiner): string {
    return String(m.displayName || m.hostname || m.address || m.connectionAddress).replace(/\.local$/i, '');
  }

  ngOnDestroy() {
    this.destroy$.next();
    this.destroy$.complete();
  }
}
