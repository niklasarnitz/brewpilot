export const androidUpdateUrl = 'https://github.com/niklasarnitz/brewpilot/releases/latest';
// No public TestFlight link exists yet. Set it here and iOS gets an "Update" button.
export const testFlightUrl: string | null = null;

// Where this platform gets a newer app, or null when there is no link to offer.
export function appUpdateUrl(os: string, testFlight: string | null = testFlightUrl) {
  if (os === 'android') return androidUpdateUrl;
  return os === 'ios' ? testFlight : null;
}

// Open the firmware update screen on connect: the machine speaks an older protocol, the app can
// install a matching release, and nothing is running. The caller makes sure it happens once.
export function shouldOfferFirmware(
  compatibility: 'current' | 'machine-older' | 'app-older',
  releaseReady: boolean,
  idle: boolean,
) {
  return compatibility === 'machine-older' && releaseReady && idle;
}
