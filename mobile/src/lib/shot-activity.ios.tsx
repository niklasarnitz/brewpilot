import { HStack, Image, Spacer, Text, VStack } from '@expo/ui/swift-ui';
import { font, foregroundStyle, monospacedDigit, padding } from '@expo/ui/swift-ui/modifiers';
import { createLiveActivity, type LiveActivityEnvironment } from 'expo-widgets';

// start is Unix ms because props travel as JSON. duration replaces the running timer after the shot.
export type ShotActivityProps = {
  group: number;
  start: number;
  weight: string;
  detail: string;
  duration?: string;
};

// Runs in the widget extension: everything it uses must be declared inside the function.
const ShotActivity = (props: ShotActivityProps, environment: LiveActivityEnvironment) => {
  'widget';
  const tint = environment.isLuminanceReduced ? '#FFFFFF' : '#0A84FF';
  const muted = { type: 'hierarchical', style: 'secondary' } as const;
  // Without fresh updates the timer could run on after the shot ended, so a stale activity hides it.
  const time = (size: number) =>
    props.duration || environment.isStale ? (
      <Text
        modifiers={[
          font({ size, weight: 'semibold' }),
          monospacedDigit(),
          ...(props.duration ? [] : [foregroundStyle(muted)]),
        ]}
      >
        {props.duration ?? '–'}
      </Text>
    ) : (
      <Text
        date={new Date(props.start)}
        // eslint-disable-next-line no-restricted-syntax -- SwiftUI Text: dateStyle is a format, not a style.
        dateStyle="timer"
        modifiers={[font({ size, weight: 'semibold' }), monospacedDigit()]}
      />
    );
  const weight = (size: number) => (
    <Text modifiers={[font({ size, weight: 'semibold' }), monospacedDigit(), foregroundStyle(tint)]}>
      {props.weight}
    </Text>
  );
  const title = `Group ${props.group}${props.duration ? ' · Done' : ''}`;
  return {
    banner: (
      <HStack modifiers={[padding({ all: 16 })]}>
        <VStack alignment="leading">
          <Text modifiers={[font({ size: 13 }), foregroundStyle(muted)]}>{title}</Text>
          {time(34)}
        </VStack>
        <Spacer />
        <VStack alignment="trailing">
          {weight(28)}
          <Text modifiers={[font({ size: 13 }), foregroundStyle(muted)]}>{props.detail}</Text>
        </VStack>
      </HStack>
    ),
    compactLeading: time(15),
    compactTrailing: weight(15),
    minimal: <Image systemName="cup.and.saucer.fill" color={tint} />,
    expandedLeading: (
      <VStack alignment="leading" modifiers={[padding({ leading: 8 })]}>
        <Text modifiers={[font({ size: 13 }), foregroundStyle(muted)]}>{title}</Text>
        {time(24)}
      </VStack>
    ),
    expandedTrailing: (
      <VStack alignment="trailing" modifiers={[padding({ trailing: 8 })]}>
        <Text modifiers={[font({ size: 13 }), foregroundStyle(muted)]}>Weight</Text>
        {weight(24)}
      </VStack>
    ),
    expandedBottom: (
      <Text modifiers={[font({ size: 13 }), foregroundStyle(muted)]}>{props.detail}</Text>
    ),
  };
};

export const shotActivity = createLiveActivity('ShotActivity', ShotActivity);
