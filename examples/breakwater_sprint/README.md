# Breakwater Sprint

AstralEngine üzerinde arcade yarış blockout'u. 1,75 km'lik kıyı yolunda dört rakiple starttan finişe yarış. Aynı yöndeki trafiği geçmek için şerit değiştir. Karşı şeritten daha hızlı geçiş mümkün. Gelen trafik yaklaşırken boşluğu gözet. Şeritler ve siper duvarları metre gridli. Yarış sınıflandırması finiş anında kilitlenir.

## Kontroller

| Eylem | Klavye | Gamepad |
| --- | --- | --- |
| Gaz | W veya Yukarı | Sağ tetik |
| Fren | S veya Aşağı | Sol tetik |
| Direksiyon | A / D veya Sol / Sağ | Sol çubuk |
| El freni | Space | X |
| Nitro | Sol Shift | A |
| Yeniden başlat | R veya Enter | Start |
| Çıkış | Esc | |

Nitroyu bıraktığında depo yenilenir. El freni aracı yavaşlatır ve yan kaymayı artırır. Duvar ve araç teması hız kaybettirir.

## Derleme

Motorun README dosyasındaki derleyici, CMake, Ninja, Vulkan SDK ve platform bağımlılıkları gerekir. Komutları depo kökünde çalıştır.

```sh
cmake --preset debug -DJPH_USE_DX12=OFF -DJPH_USE_VK=OFF -DJPH_USE_MTL=OFF -DJPH_USE_CPU_COMPUTE=OFF
cmake --build --preset debug --target breakwater_sprint_package breakwater_sprint_tests astral_luau_check astral_features
ctest --preset debug -R '^breakwater_sprint_'
build/debug/packages/breakwater_sprint/breakwater_sprint
```

Windows'ta paket içindeki `breakwater_sprint.exe` kullanılır. Çalıştırılabilir dosya ve `breakwater_sprint.apak` aynı klasörde durmalıdır.

## Prototip mimarisi

- `assets/features/race/feature.json` fizik, trafik ve nitro ayarlarını tutar. Luau 60 Hz sabit adımda sıralama, rakip kararı, trafik akışı ve teması günceller.
- Yarış simülasyonu araçları pist boyunca metre ve şerit ekseni boyunca yatay konumla temsil eder. Oyun direksiyon, çekiş ve el freni için arcade kuralları kullanır. Kamera ve araç modelleri bu durumu dünya koordinatlarına taşır.
- `src/road.cpp` yol geometrisini ve ölçü çizgilerini oluşturur. `src/presentation.cpp` takip kamerasını, blockout araçları ve sesleri yönetir. HUD `src/hud.cpp` içindedir.
