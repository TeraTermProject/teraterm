# 単体テスト

Tera Term のソースの単体テストです。
[GoogleTest](https://github.com/google/googletest) を使用します。

## 構成

- `CMakeLists.txt`
  - GoogleTest をダウンロードして、テストと一緒にビルドする
  - テスト対象は、本体の `common_static` (`teraterm/common`) をリンクする
- `inifile_com_test.cpp`
  - `teraterm/common/inifile_com.cpp` のテスト

テストのファイル名は、対象のソースの名前に `_test` を付けます。
テストを追加するときは、`CMakeLists.txt` の `add_executable()` に
ファイルを追加します。

## ビルド

cmake 3.16 以上が必要です。
configure のときに GoogleTest をダウンロードするので、
ネットワークに接続している必要があります。

Visual Studio 2022 の例

    cmake -G "Visual Studio 17 2022" -A x64 -S . -B build
    cmake --build build --config Release

## 実行

    build\Release\unit_test.exe

速度の計測 (`Performance`) は時間がかかります。
除いて実行するときは次のようにします。

    build\Release\unit_test.exe --gtest_filter=-*Performance

1つのテストだけ実行する例

    build\Release\unit_test.exe --gtest_filter=*NewFile

ctest から実行することもできます。
テスト1つが1プロセスになるので、`-j` で並列に実行できます。

    ctest --test-dir build -C Release -j 4

速度の計測を除く例

    ctest --test-dir build -C Release -j 4 -E Performance
