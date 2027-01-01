import { ComponentFixture, TestBed } from '@angular/core/testing';
import { FormsModule } from '@angular/forms';
import { NO_ERRORS_SCHEMA } from '@angular/core';
import { provideHttpClient } from '@angular/common/http';
import { HttpTestingController, provideHttpClientTesting } from '@angular/common/http/testing';
import { provideToastr } from 'ngx-toastr';

import { AutotuneComponent } from './autotune.component';
import { LottupNumberPipe } from '../../pipes/lottup-number.pipe';
import { LottupDatePipe } from '../../pipes/lottup-date.pipe';

describe('AutotuneComponent', () => {
  let fixture: ComponentFixture<AutotuneComponent>;
  let http: HttpTestingController;

  beforeEach(() => {
    jasmine.clock().install();
    TestBed.configureTestingModule({
      declarations: [AutotuneComponent],
      imports: [FormsModule, LottupNumberPipe, LottupDatePipe],
      providers: [provideHttpClient(), provideHttpClientTesting(), provideToastr()],
      schemas: [NO_ERRORS_SCHEMA],
    });
    http = TestBed.inject(HttpTestingController);
    fixture = TestBed.createComponent(AutotuneComponent);
  });

  afterEach(() => {
    fixture.destroy();
    jasmine.clock().uninstall();
  });

  function poll(status: object) {
    jasmine.clock().tick(3000);
    http.match('/api/autotune').filter(r => !r.cancelled).forEach(r => r.flush({ state: 'idle', message: '', ...status }));
    fixture.detectChanges();
  }

  it("starts from the board's power limit, then leaves it to the user", () => {
    const c = fixture.componentInstance;
    poll({ defaultMaxPower: 160, maxPowerLimit: 200 });
    expect(c.maxPower).toBe(160);
    expect(fixture.nativeElement.textContent).toContain('This board allows up to 200 W');
    c.maxPower = 120;
    poll({ defaultMaxPower: 160, maxPowerLimit: 200 });
    expect(c.maxPower).toBe(120);
  });

  it('shows the saved table of the last full run after a restart, and can start from it', () => {
    const c = fixture.componentInstance;
    poll({ results: [] });
    expect(fixture.nativeElement.querySelector('[data-testid="last-run"]')).toBeNull();
    expect(fixture.nativeElement.querySelector('[data-testid="from-last-run"]')).toBeNull();

    const row = { frequency: 675, voltage: 1175, ok: true, hashrate: 10953, errorPercentage: 2, validHashrate: 10731, power: 164.5, joulesPerTh: 15.3, temp: 60, vrTemp: 48, applied: true };
    poll({ results: [], lastRun: { time: 1798500000, profile: 'max', maxPower: 165, results: [row] } });
    expect(c.rows.length).toBe(1);
    expect(fixture.nativeElement.querySelector('[data-testid="last-run"]').textContent).toContain('165 W');
    expect(fixture.nativeElement.querySelector('table').textContent).toContain('675');

    fixture.nativeElement.querySelector('[data-testid="from-last-run"]').click();
    const sent = http.expectOne(r => r.method === 'POST' && r.url === '/api/autotune');
    expect(sent.request.body.mode).toBe('saved');
    // A run of its own replaces the saved table on the page
    sent.flush({ state: 'running', message: '', results: [{ ...row, frequency: 600, applied: false }], lastRun: { time: 1798500000, profile: 'max', maxPower: 165 } });
    fixture.detectChanges();
    expect(c.rows[0].frequency).toBe(600);
    expect(fixture.nativeElement.querySelector('[data-testid="last-run"]')).toBeNull();
  });

  it('keeps 25 W when the firmware sends no limit', () => {
    poll({});
    expect(fixture.componentInstance.maxPower).toBe(25);
    expect(fixture.nativeElement.textContent).not.toContain('This board allows');
  });
});
