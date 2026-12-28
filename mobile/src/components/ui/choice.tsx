import { View } from 'react-native';
import { Host, Picker } from '@expo/ui';
import { Text } from '@/components/ui/text';
import { useLargeText } from '@/hooks/use-large-text';

type ChoiceProps = Readonly<{
  label: string; options: readonly string[]; value: number; onChange: (value: number) => void; blocked?: boolean;
}>;

function Options({ label, options, value, onChange, blocked }: ChoiceProps) {
  return (
    <Picker accessibilityLabel={label} selectedValue={value} enabled={!blocked} onValueChange={onChange}>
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
    <View className={largeText ? 'w-full gap-1' : 'flex-1 gap-1'}>
      <Text variant="detail" tone="muted">{props.label}</Text>
      <View className="min-h-12 justify-center rounded-xl ios:bg-page">
        <Host matchContents={{ vertical: true }} style={{ width: '100%' }}>
          <Options {...props} />
        </Host>
      </View>
    </View>
  );
}
