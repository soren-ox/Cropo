param([Parameter(Mandatory=$true)][string]$ImagePath,[string]$LanguageTag='auto')
$ErrorActionPreference='Stop'
$ProgressPreference='SilentlyContinue'
[Console]::OutputEncoding=New-Object System.Text.UTF8Encoding($false)
try {
    Add-Type -AssemblyName System.Runtime.WindowsRuntime
    $null=[Windows.Storage.StorageFile,Windows.Storage,ContentType=WindowsRuntime]
    $null=[Windows.Storage.Streams.IRandomAccessStream,Windows.Storage.Streams,ContentType=WindowsRuntime]
    $null=[Windows.Graphics.Imaging.BitmapDecoder,Windows.Graphics.Imaging,ContentType=WindowsRuntime]
    $null=[Windows.Graphics.Imaging.SoftwareBitmap,Windows.Graphics.Imaging,ContentType=WindowsRuntime]
    $null=[Windows.Media.Ocr.OcrEngine,Windows.Foundation,ContentType=WindowsRuntime]
    $null=[Windows.Globalization.Language,Windows.Globalization,ContentType=WindowsRuntime]
    $awaitMethod=[System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {$_.Name -eq 'AsTask' -and $_.IsGenericMethod -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1'} | Select-Object -First 1
    function Await($operation,[Type]$resultType) {
        $task=$awaitMethod.MakeGenericMethod($resultType).Invoke($null,@($operation))
        $task.Wait()
        return $task.Result
    }
    $installed=@([Windows.Media.Ocr.OcrEngine]::AvailableRecognizerLanguages)
    $languages=@($installed | ForEach-Object {@{tag=$_.LanguageTag;name=$_.NativeName}})
    if($LanguageTag -eq 'auto') {
        $engine=[Windows.Media.Ocr.OcrEngine]::TryCreateFromUserProfileLanguages()
    } elseif($LanguageTag -in 'eng','jpn','kor') {
        $prefix=@{eng='en';jpn='ja';kor='ko'}[$LanguageTag]
        $selected=$installed | Where-Object {$_.LanguageTag.Split('-')[0] -eq $prefix} | Select-Object -First 1
        if(!$selected -and $LanguageTag -eq 'eng') {
            # Windows' Chinese recognizer also reads Latin text.
            $selected=$installed | Where-Object {$_.LanguageTag -like 'zh*'} | Select-Object -First 1
        }
        if($selected) {$engine=[Windows.Media.Ocr.OcrEngine]::TryCreateFromLanguage($selected)}
    } else {
        $engine=[Windows.Media.Ocr.OcrEngine]::TryCreateFromLanguage([Windows.Globalization.Language]::new($LanguageTag))
    }
    if($null -eq $engine) {throw 'No matching Windows OCR language is installed. Add a language under Windows Settings > Time & language.'}
    $file=Await ([Windows.Storage.StorageFile]::GetFileFromPathAsync([IO.Path]::GetFullPath($ImagePath))) ([Windows.Storage.StorageFile])
    $stream=Await ($file.OpenAsync([Windows.Storage.FileAccessMode]::Read)) ([Windows.Storage.Streams.IRandomAccessStream])
    try {
        $decoder=Await ([Windows.Graphics.Imaging.BitmapDecoder]::CreateAsync($stream)) ([Windows.Graphics.Imaging.BitmapDecoder])
        $bitmap=Await ($decoder.GetSoftwareBitmapAsync()) ([Windows.Graphics.Imaging.SoftwareBitmap])
        try {
            if($bitmap.PixelWidth -gt [Windows.Media.Ocr.OcrEngine]::MaxImageDimension -or $bitmap.PixelHeight -gt [Windows.Media.Ocr.OcrEngine]::MaxImageDimension) {throw 'Image exceeds Windows OCR size limit.'}
            $result=Await ($engine.RecognizeAsync($bitmap)) ([Windows.Media.Ocr.OcrResult])
            $lines=@(foreach($line in $result.Lines) {
                $words=@(foreach($word in $line.Words) {
                    $r=$word.BoundingRect
                    @{text=$word.Text;x=$r.X;y=$r.Y;w=$r.Width;h=$r.Height}
                })
                @{text=$line.Text;words=$words}
            })
            @{ok=$true;text=($lines.text -join "`n");lines=$lines;language=$engine.RecognizerLanguage.LanguageTag;languages=$languages} | ConvertTo-Json -Depth 6 -Compress
        } finally {$bitmap.Dispose()}
    } finally {$stream.Dispose()}
} catch {
    @{ok=$false;error=$_.Exception.GetBaseException().Message;languages=@($languages)} | ConvertTo-Json -Depth 6 -Compress
    exit 1
}
