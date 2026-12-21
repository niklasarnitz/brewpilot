import { requireOptionalNativeModule } from 'expo';

type BrewPilotLanModule = {
  needsLocalNetworkPermission?(): boolean;
  discover(): Promise<{ identity: string; address: string }[]>;
  exchange(host: string, route: 'session' | 'command' | 'status' | 'firmware' | 'firmwareInstall' | 'firmware/check', pin: string, bearer: string, payload: string): Promise<{ status: number; body: string }>;
};

export default requireOptionalNativeModule<BrewPilotLanModule>('BrewPilotLan');
