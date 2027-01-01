
## ドキュメント

- Tera Term ドキュメント
    - en/
    - ja/
- プロジェクトページのコンテンツ
    - web/

## スクリプトなど

- makechm.bat
    - chm作成スクリプト
    - Windows batファイル
    - convtext.bat を呼び出す
- makechm_chmcmd.bat
    - chmcmd を使った chm 作成スクリプト
- hhp_for_chmcmd.pl
    - chmcmd 用の hhp 生成スクリプト
- convtext.bat
    - txt, html変換スクリプト
- convert_web.sh
    - txt,md を txt,html へ変換、webサーバー用
    - [プロジェクトページの更新手順](https://github.com/TeraTermProject/teraterm/wiki/Update-Project-page)
- perlスクリプト
    - 2sjis.pl
        - txt, html変換スクリプト
    - htmlhelp_index_make.pl
        - hhk 生成スクリプト
    - htmlhelp_update_check.pl
    - Markdown_1.0.1/
        - markdown 変換スクリプト
            - https://daringfireball.net/projects/markdown/
- linkchecker.bat
    - htmlドキュメント内のリンクをチェック
    - [linkchecker](https://github.com/saoyagi2/linkchecker)を使用
    - 次のパッケージを事前にインストールしておく
      - cygwinのperl時
        - perl-XML-Parser
    - `linkchecker.bat`を実行する
- linkchecker_lychee.bat
    - `linkchecker_lychee.cmake`を実行する
- linkchecker_lychee.cmake
    - [lychee](https://github.com/lycheeverse/lychee/)を使ったリンクチェック
    - htmlをUTF-8に変換してからチェックする
    - 次のパッケージを事前にインストールしておく
      - cygwinのlibiconv (iconv)
        - `..\buildtools\install_cygwin.bat`でインストールされる
- linkchecker_md.bat
    - lycheeを使ったMarkdownドキュメントのチェック

## hhp ファイル

- FILES セクション
    - chm ファイルに含める html, txt を書く
    - 画像, css は、html からのリンクをたどって自動で含まれる
- ALIAS セクション
    - プログラムから参照するページを書く
    - 名前は helpid.h で定義したものを使用する
    - 同じページを指す名前は1つにする
- MAP セクション
    - 名前と番号の対応
    - helpid.h (teraterm/common/) を読み込む
