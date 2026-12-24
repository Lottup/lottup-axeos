import { ComponentFixture, TestBed } from '@angular/core/testing';
import { FormsModule } from '@angular/forms';
import { NO_ERRORS_SCHEMA } from '@angular/core';
import { provideHttpClient } from '@angular/common/http';
import { HttpTestingController, provideHttpClientTesting } from '@angular/common/http/testing';
import { provideToastr } from 'ngx-toastr';

import { AutotuneComponent } from './autotune.component';

describe('AutotuneComponent', () => {
  let fixture: ComponentFixture<AutotuneComponent>;
  let http: HttpTestingController;

  beforeEach(() => {
    jasmine.clock().install();
    TestBed.configureTestingModule({
      declarations: [AutotuneComponent],
      imports: [FormsModule],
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

  it('keeps 25 W when the firmware sends no limit', () => {
    poll({});
    expect(fixture.componentInstance.maxPower).toBe(25);
    expect(fixture.nativeElement.textContent).not.toContain('This board allows');
  });
});
