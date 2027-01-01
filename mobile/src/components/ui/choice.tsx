import { Host, Picker } from '@expo/ui';
import { View } from 'react-native';
import { Text } from '@/components/ui/text';
import { VStack } from '@/components/ui/vstack';
import { useLargeText } from '@/hooks/use-large-text';

type ChoiceProps = Readonly<{
  blocked?: boolean; label: string; onChange: (value: number) => void; options: readonly string[]; value: number;
}>;

function Options({ label, options, value, onChange, blocked }: ChoiceProps) {
  return (
    <Picker accessibilityLabel={label} enabled={!blocked} onValueChange={onChange} selectedValue={value}>
      {options.map((name, index) => <Picker.Item key={name} label={name} value={index} />)}
    </Picker>
  );
}

export function Choice(props: ChoiceProps) {
  return (
    <View className="flex-row flex-wrap items-center justify-between gap-2">
      <Text>{props.label}</Text>
      <Host matchContents>
        <Options {...props} />
      </Host>
    </View>
  );
}

// Narrows a list. Filters share a wrapping row in equal widths, or take a line each with large text. The Android picker draws its own box.
export function Filter(props: ChoiceProps) {
  const largeText = useLargeText();
  return (
    <VStack className={largeText ? 'w-full' : 'flex-1'} spacing={1}>
      <Text tone="muted" variant="detail">{props.label}</Text>
      <View className="min-h-12 justify-center rounded-xl ios:bg-page">
        <Host matchContents={{ vertical: true }} style={{ width: '100%' }}>
          <Options {...props} />
        </Host>
      </View>
    </VStack>
  );
}
