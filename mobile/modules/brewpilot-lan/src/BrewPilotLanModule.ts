import { requireOptionalNativeModule } from 'expo';

type BrewPilotLanModule = {
  needsLocalNetworkPermission?(): boolean;
  discover(): Promise<{ identity: string; address: string }[]>;
  exchange(host: string, route: 'session' | 'command' | 'status', pin: string, bearer: string, payload: string): Promise<string>;
};

export default requireOptionalNativeModule<BrewPilotLanModule>('BrewPilotLan');
