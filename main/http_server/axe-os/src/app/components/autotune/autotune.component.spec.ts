import { ComponentFixture, TestBed } from '@angular/core/testing';
import { FormsModule } from '@angular/forms';
import { NO_ERRORS_SCHEMA } from '@angular/core';
import { provideHttpClient } from '@angular/common/http';
import { HttpTestingController, provideHttpClientTesting } from '@angular/common/http/testing';
import { provideToastr } from 'ngx-toastr';

import { AutotuneComponent } from './autotune.component';
import { LottupNumberPipe } from '../../pipes/lottup-number.pipe';

describe('AutotuneComponent', () => {
  let fixture: ComponentFixture<AutotuneComponent>;
  let http: HttpTestingController;

  beforeEach(() => {
    jasmine.clock().install();
    TestBed.configureTestingModule({
      declarations: [AutotuneComponent],
      imports: [FormsModule, LottupNumberPipe],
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

  it('shows what Keep tuned did this week and why the power limit is lower', () => {
    poll({ defaultMaxPower: 160, maxPowerLimit: 200, keepTuned: { enabled: true, pausedBySchedule: false, tunedFrequency: 600, tunedVoltage: 1150, lastAction: 'Watching' } });
    expect(fixture.nativeElement.querySelector('[data-testid="kt-week"]')).toBeNull();
    expect(fixture.nativeElement.querySelector('[data-testid="psu-cap"]')).toBeNull();
    poll({ defaultMaxPower: 160, maxPowerLimit: 172.8, powerSupplyCap: 172.8, keepTuned: { enabled: true, pausedBySchedule: false, tunedFrequency: 600, tunedVoltage: 1150, lastAction: 'Watching',
      week: { stepsDown: 34, voltageRaises: 2, chipSteps: 3, lostPercent: 6.04 } } });
    const text = fixture.nativeElement.querySelector('[data-testid="kt-week"]').textContent.replace(/\s+/g, ' ');
    expect(text).toContain('34 steps down for heat or power, 2 voltage raises, 3 single-chip steps down');
    expect(text).toContain('About 6.0% less hashrate');
    expect(fixture.nativeElement.querySelector('[data-testid="psu-cap"]')).not.toBeNull();
  });

  it('keeps 25 W when the firmware sends no limit', () => {
    poll({});
    expect(fixture.componentInstance.maxPower).toBe(25);
    expect(fixture.nativeElement.textContent).not.toContain('This board allows');
  });
});
