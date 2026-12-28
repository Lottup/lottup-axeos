import { Component, Inject, LOCALE_ID, OnDestroy } from '@angular/core';
import { formatNumber } from '@angular/common';
import { HttpClient, HttpErrorResponse } from '@angular/common/http';
import { Subject, catchError, of, switchMap, takeUntil, timer } from 'rxjs';
import { ToastrService } from 'ngx-toastr';

// Lottup AxeOS: on-device autotune (see main/tasks/autotune_task.c).

export interface IAutotuneResult {
  frequency: number;
  voltage: number;
  ok: boolean;
  hashrate?: number;
  errorPercentage?: number;
  validHashrate?: number;
  power?: number;
  joulesPerTh?: number;
  temp?: number;
  vrTemp?: number;
  note?: string;
  applied: boolean;
}

export interface IAutotuneStatus {
  state: 'idle' | 'running' | 'done' | 'stopped' | 'aborted';
  message: string;
  defaultMaxPower?: number;
  maxPowerLimit?: number;
  chipOffsets?: number[];   // boards with several chips: MHz above or below the common frequency
  profile?: 'max' | 'efficiency';
  originalFrequency?: number;
  originalVoltage?: number;
  elapsedSeconds?: number;
  frequency?: number;
  voltage?: number;
  phase?: 'settling' | 'measuring';
  phaseSecondsLeft?: number;
  results: IAutotuneResult[];
  keepTuned?: {
    enabled: boolean;
    pausedBySchedule: boolean;
    pausedByQuiet?: boolean;
    tunedFrequency: number;
    tunedVoltage: number;
    lastAction: string;
  };
}

@Component({
  selector: 'app-autotune',
  templateUrl: './autotune.component.html',
  standalone: false
})
export class AutotuneComponent implements OnDestroy {
  public status?: IAutotuneStatus;
  public busy = false;

  public profile: 'max' | 'efficiency' = 'max';
  public maxTemp = 68;
  public maxVrTemp = 80;
  public maxPower = 25;
  public errorTarget = 3;
  public perChip = true;

  private powerInitialized = false;
  private destroy$ = new Subject<void>();

  constructor(
    private http: HttpClient,
    private toastr: ToastrService,
    @Inject(LOCALE_ID) private locale: string,
  ) {
    timer(0, 3000).pipe(
      switchMap(() => this.http.get<IAutotuneStatus>('/api/autotune').pipe(catchError(() => of(undefined)))),
      takeUntil(this.destroy$)
    ).subscribe(status => {
      if (status) this.status = status;
      // Start from what this board can handle, then leave it to the user
      if (status?.defaultMaxPower && !this.powerInitialized) {
        this.powerInitialized = true;
        this.maxPower = status.defaultMaxPower;
      }
    });
  }

  get running(): boolean {
    return this.status?.state === 'running';
  }

  start(quick = false) {
    this.busy = true;
    this.http.post<IAutotuneStatus>('/api/autotune', {
      action: 'start',
      mode: quick ? 'quick' : 'full',
      profile: this.profile,
      maxTemp: this.maxTemp,
      maxVrTemp: this.maxVrTemp,
      maxPower: this.maxPower,
      errorTarget: this.errorTarget,
      perChip: this.perChip && !!this.status?.chipOffsets,
    }).subscribe({
      next: status => {
        this.status = status;
        this.busy = false;
        this.toastr.success(quick ? 'Quick re-tune started' : 'Autotune started');
      },
      error: (err: HttpErrorResponse) => {
        this.busy = false;
        this.toastr.error(typeof err.error === 'string' && err.error ? err.error : 'Could not start the autotune');
      }
    });
  }

  stop() {
    this.busy = true;
    this.http.post<IAutotuneStatus>('/api/autotune', { action: 'stop' }).subscribe({
      next: status => {
        this.status = status;
        this.busy = false;
        this.toastr.info('Stopping, the original settings will be restored');
      },
      error: () => {
        this.busy = false;
        this.toastr.error('Could not stop the autotune');
      }
    });
  }

  setKeepTuned(enabled: boolean) {
    this.http.post<IAutotuneStatus>('/api/autotune', { action: 'keepTuned', enabled }).subscribe({
      next: status => {
        this.status = status;
        this.toastr.success(enabled ? 'Keep tuned is on' : 'Keep tuned is off');
      },
      error: () => this.toastr.error('Could not change Keep tuned'),
    });
  }

  /** The chips that don't run on the common frequency, if any. */
  get chipOffsets(): number[] {
    const offsets = this.status?.chipOffsets ?? [];
    return offsets.some(o => o !== 0) ? offsets : [];
  }

  formatOffset(mhz: number): string {
    const text = formatNumber(Math.abs(mhz), this.locale, '1.0-2');
    return mhz > 0 ? `+${text}` : mhz < 0 ? `-${text}` : text;
  }

  formatDuration(seconds?: number): string {
    if (seconds === undefined) return '';
    const m = Math.floor(seconds / 60);
    const s = Math.floor(seconds % 60);
    return m > 0 ? `${m}m ${s.toString().padStart(2, '0')}s` : `${s}s`;
  }

  ngOnDestroy() {
    this.destroy$.next();
    this.destroy$.complete();
  }
}
