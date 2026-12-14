$ErrorActionPreference = 'Stop'

Set-Location -LiteralPath $PSScriptRoot
$env:GOOGLE_APPLICATION_CREDENTIALS = 'C:\SmartLock-Secrets\service-account.json'
$env:HOST = '0.0.0.0'
$env:PORT = '3001'

npm start
