Pod::Spec.new do |s|
  s.name           = 'BrewPilotLan'
  s.version        = '1.0.0'
  s.summary        = 'BrewPilot Bonjour discovery and pinned HTTPS'
  s.author         = 'BrewPilot contributors'
  s.homepage       = 'https://github.com/niklasarnitz/brewpilot'
  s.platforms      = { :ios => '16.4' }
  s.source         = { git: 'https://github.com/niklasarnitz/brewpilot.git' }
  s.static_framework = true

  s.dependency 'ExpoModulesCore'

  # Swift/Objective-C compatibility
  s.pod_target_xcconfig = {
    'DEFINES_MODULE' => 'YES',
  }

  s.source_files = "**/*.{h,m,mm,swift,hpp,cpp}"
end
