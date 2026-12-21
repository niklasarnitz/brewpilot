#pragma once

// Scenarios defined in the suite files and run by state-machine.cpp.

// transition-matrix.cpp
void boundedTransitionMatrix();

// boot.cpp
void testFirmwareBoot();
void testIntegratedAcceptance();
void testWeightUpgradeAcceptance();

// AcceptanceNetwork.cpp
namespace network { struct Command; struct Packet; }
network::Command acceptanceBackflushCommand();
bool acceptanceLegacyNetwork(const network::Packet &packet);

// diagnostics.cpp
void diagnosticJournal();
void diagnosticJournalRecovery();
void machineProtocol();

// usage.cpp
void usageDispensing();
void usageBatchAndResets();
void usageRecovery();
void usageLoadRetry();
void usageWeightOutcomes();
void usageConcurrentOperations();

void cleaningSettings();
void cleaningPausedRecovery();
void cleaningTiming();
void cleaningReminders();
void cleaningLoadRetry();

// settings.cpp
void settingsKeyMapping();
void settingsInvalidAndLoadFailure();
void persistencePowerCuts();
void doseMarkerFaults();
void legacyDoseMigration();
void unconfirmedModeCommit();
void doseRecoveryAndRepair();
void teaAndCalibrationRecovery();
void corruptStorageIsIsolated();
void backflushSetting();
void standaloneDeviceDrivers();

// main.cpp
void failedStoragePreservesSettings();
void programmingDoesNotCaptureOtherDrinks();
void programmingCancelPreservesLastDose();
void stopWinsOverBackflush();
void normalDosesAndBoilerStillStop();
void extractionNoPulseLimit();
void backflushRemainsBoundedWithoutFlow();

// history.cpp
void doseSettings();
void shotHistory();
void flashWritesWaitForClosedValves();

// rolling-correction.cpp
void rollingCorrection();
void correctionPersistence();
void correctionWriteFaults();
void correctionPowerCuts();
void correctionSettlementDuringEdits();
void correctionInvalidation();

// group-state.cpp
void calibration();
void weightShotRecords();
void confirmedDoseChanges();
void weightSessionsAreGroupScoped();
void scaleSettings();
void weightDoses();
void weightProgramming();
void timedWeightProgramming();
void timedWeightCancel();
void timedWeightAmbiguousWrite();
void programResultBlocksItsGroup();
void doseContracts();
void continuousAndOwnership();
void programmingContracts();
void backflushContracts();
void prolongedGroupExtractions();
void pulseBoundaryContracts();
void backflushExtractionRollover();
void backflushPauseRollover();

// boiler-tea-state.cpp
void boilerSamplingAndOverfill();
void boilerFillingHasNoDeadline();
void firmwareUpdateNeedsSettledMachine();
void firmwareUpdateKeepsBoilerFilled();
void teaNormalOperation();
void teaProgramming();
void teaNormalRollover();
void teaLearningRollover();

// firmware-update.cpp
void firmwareUpdateEntry();
void firmwareUpdateTransfer();
void firmwareUpdateRejections();

// firmware-releases.cpp
void firmwareReleaseSelection();
void firmwareReleaseAssetPair();
void firmwareReleaseInstalledVersion();

// home-assistant-update.cpp
void haFirmwareDiscovery();
void haFirmwareSchedule();
void haFirmwareInstall();

// button-events.cpp
void runButtonEventTests();

// input-output.cpp
void runInputOutputTests();
