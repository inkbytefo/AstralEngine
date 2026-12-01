# Iron Quay

AstralEngine üzerinde tek oyunculu, çevrimdışı bir arena FPS'i. Beş robot gözcü üç bağlantılı liman rotasında devriye geziyor. 120 saniyede 15 gözcü devre dışı bırak. Gözcüler görüş hattı bulunca saldırır. Siper görüşü ve atışları keser. Her skor hem canı hem yedek mühimmatı biraz yeniler. Devre dışı kaldığında başlangıç noktasında kısa bir korumayla tekrar doğarsın.

## Kontroller

| Girdi | Eylem |
| --- | --- |
| WASD | Hareket |
| Fare / ok tuşları | Bakış |
| Sol tık / F | Ateş |
| Sağ tık | Nişan |
| Sol Shift | İleri sprint |
| Space | Zıpla |
| R | Şarjör değiştir |
| Enter | Sonuç ekranından yeni maç |
| Esc | Çıkış |

## Derleme

Depo kökünden, motorun README dosyasında belirtilen derleyici, CMake, Ninja, Vulkan SDK ve platform geliştirme bağımlılıklarıyla çalıştır. Jolt'un kullanılmayan hesaplama arka uçlarını kapatan bayraklar bu oyun için DXC bağımlılığını kaldırır.

```sh
cmake --preset debug -DJPH_USE_DX12=OFF -DJPH_USE_VK=OFF -DJPH_USE_MTL=OFF -DJPH_USE_CPU_COMPUTE=OFF
cmake --build --preset debug --target iron_quay_package iron_quay_tests astral_luau_check astral_features
ctest --preset debug -R '^iron_quay_'
build/debug/packages/iron_quay/iron_quay
```

Windows'ta aynı hedefi x64 Native Tools Command Prompt ile derle ve paket içindeki `iron_quay.exe` dosyasını çalıştır. Paket, çalıştırılabilir dosyayı ve yanındaki `iron_quay.apak` varlık arşivini birlikte kullanır.

## Blockout ve oyun kodu

- `assets/scenes/yard.scene` liman geometrisini, ışığı, oyuncu başlangıcını ve devriye noktalarını içerir. Bir siperin boyutunu değiştirmek için `Transform.scale` değerini metre cinsinden düzenle. Statik kutular yüklenirken çarpışma boyutu bu değerden hesaplanır.
- `assets/prefabs/sentinel.prefab` gözcü modelini ve çarpışma gövdesini tanımlar. Her gözcünün başlangıç noktası, devriye hedefi ve tepki süresi sahne dosyasındadır.
- `assets/materials/grid-floor.material` ve ondan türeyen renkler aynı dünya koordinatlarına hizalanır. İnce çizgiler 1 m, belirgin çizgiler 5 m aralıklıdır.
- `assets/features/skirmish` giriş eşlemesini, maç ayarlarını ve 60 Hz oyun kurallarını tutar. `src/presentation.cpp` kamera, birinci şahıs silah modeli, HUD, efekt ve sesleri yönetir.
