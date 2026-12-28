import { use } from 'react';
import { ScrollView, View } from 'react-native';
import { doseModeLabels, hasTwoGroups } from '@/ble/protocol';
import { KeySymbol } from '@/components/dose-name';
import { TabHeader } from '@/components/machine/tab-header';
import { BlockHint } from '@/components/ui/block-hint';
import { Card } from '@/components/ui/card';
import { Notice } from '@/components/ui/notice';
import { LinkRow, Rows } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { writeBlock } from '@/lib/activities';
import { doseAmount, doseKeys, doseSummary, dosesUnavailable } from '@/lib/doses';
import { notInBrewByWeight } from '@/lib/program-progress';

// What each key does. The values are read all the time, so this page has no refresh.
export default function Doses() {
  const { settings, settingsFresh, snapshot } = use(MachineContext)!;
  const loaded = settings?.doseState === 'loaded';
  return (
    <ScrollView
      className="bg-page"
      contentInsetAdjustmentBehavior="automatic"
      contentContainerClassName="gap-4 px-4 pb-5 ios:px-5"
    >
      <TabHeader title="Doses" />
      {!settings && <Text variant="detail" tone="muted">Reading the doses…</Text>}
      {settings && !loaded && <Notice message={`${dosesUnavailable}.`} />}
      {hasTwoGroups(snapshot) && <Text variant="detail" tone="muted">Applies to both groups.</Text>}
      <Card className="py-0.5">
        <Rows>
          {doseKeys.map((button) => {
            const { name, detail, amount } = doseSummary(settings, button, settingsFresh);
            return (
              <LinkRow key={button} icon={<KeySymbol button={button} />} label={name} detail={detail} value={amount}
                href={{ pathname: '/doses/[key]', params: { key: button } }} />
            );
          })}
        </Rows>
      </Card>
      <Card className="py-0.5">
        {/* 0 means not set, or not known after an uncertain write. */}
        <LinkRow label="Hot water" value={settings && (settings.teaMs ? doseAmount(2, settings.teaMs) : 'No time')} href="/doses/hot-water" />
      </Card>
      {settings && <ProgramByWeight />}
      <Card className="py-0.5">
        <LinkRow label="Dose mode" value={loaded ? doseModeLabels[settings.mode] : ''} href="/doses/mode" />
      </Card>
    </ScrollView>
  );
}

function ProgramByWeight() {
  const session = use(MachineContext)!;
  const { settings, balance } = session;
  const byWeight = settings?.mode === 1;
  const ready = !byWeight && !!settings?.scale;
  const reason = writeBlock({ online: !!balance && !balance.monitorLost, updating: !!session.updating, busy: false });
  const detail = byWeight ? notInBrewByWeight : 'Weigh one shot to set a key. No scale needed afterwards.';
  return (
    <>
      <Card className="py-0.5">
        {ready ? (
          <LinkRow label="Program by weight" detail={detail} href="/doses/program" off={!!reason || settings.doseState !== 'loaded'} />
        ) : (
          <View className="py-2">
            <Text>Program by weight</Text>
            <Text variant="detail" tone="muted">{detail}</Text>
          </View>
        )}
        {!settings?.scale && <LinkRow label="Pair a scale" href="/settings/scale" withAnchor />}
      </Card>
      {ready && <BlockHint reason={reason} />}
    </>
  );
}
