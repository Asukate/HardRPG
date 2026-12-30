# Shows the page on this computer only, with what Windows already has: http://localhost:8790/
param([int]$Port = 8790, [switch]$NoBrowser)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath($PSScriptRoot) + '\'
$types = @{ '.html' = 'text/html; charset=utf-8'; '.js' = 'text/javascript; charset=utf-8'; '.css' = 'text/css; charset=utf-8'; '.json' = 'application/json'
  '.svg' = 'image/svg+xml'; '.wasm' = 'application/wasm'; '.ttf' = 'font/ttf'; '.txt' = 'text/plain; charset=utf-8' }
$server = New-Object Net.HttpListener
$server.Prefixes.Add("http://localhost:$Port/")
try { $server.Start() } catch { Write-Host "Port $Port is in use. Is the Game Packer already open?"; exit 1 }
Write-Host "Game Packer: http://localhost:$Port/"
Write-Host 'Keep this window open while you pack. Close it when you are done.'
if (-not $NoBrowser) { Start-Process "http://localhost:$Port/" }
while ($server.IsListening) {
  $c = $server.GetContext()
  try {
    $name = [Uri]::UnescapeDataString($c.Request.Url.AbsolutePath).TrimStart('/')
    if (-not $name) { $name = 'index.html' }
    $file = [IO.Path]::GetFullPath((Join-Path $root $name))
    $type = $types[[IO.Path]::GetExtension($file).ToLower()]
    if ($type -and $file.StartsWith($root, [StringComparison]::OrdinalIgnoreCase) -and [IO.File]::Exists($file)) {
      $bytes = [IO.File]::ReadAllBytes($file)
      $c.Response.ContentType = $type
      $c.Response.Headers.Add('Cache-Control', 'no-cache')
      $c.Response.ContentLength64 = $bytes.Length
      if ($c.Request.HttpMethod -ne 'HEAD') { $c.Response.OutputStream.Write($bytes, 0, $bytes.Length) }
    } else { $c.Response.StatusCode = 404 }
  } catch { } finally { try { $c.Response.Close() } catch { } }
}
