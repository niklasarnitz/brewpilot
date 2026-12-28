import { Alert } from 'react-native';

export function confirmChange(title: string, message: string, label: string, run: () => void) {
  Alert.alert(title, message, [
    { text: 'Cancel', style: 'cancel' },
    { text: label, style: 'destructive', onPress: run },
  ]);
}
