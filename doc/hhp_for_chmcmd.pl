#! /usr/bin/perl

#
# chmcmd 用の hhp ファイルを生成する
#
# Usage:
#  perl hhp_for_chmcmd.pl teraterm.hhp teraterm_chmcmd.hhp
#  perl hhp_for_chmcmd.pl teraterm.hhp teraterm_chmcmd.hhp --run chmcmd
#
#  - --run をつけると、生成した hhp で chmcmd を実行する
#    - このスクリプトがつけた #top への "Error: Anchor ... undefined" は
#      表示しない
#      (Visual Studio のビルドは、"Error:" で始まる行があると失敗する)
#  - 入力の hhp は HTML Help Workshop (hhc.exe) 用のもの
#  - 出力の hhp は、入力の hhp と同じフォルダに置くこと
#    (hhp の中のパスは hhp のあるフォルダが基準のため)
#
# [ALIAS] のリンク先にアンカー (#top) をつける
#  - chmcmd (Free Pascal) は、アンカーのない行を ID の対応表 (#IVB) に
#    入れない
#  - hhc.exe は、すべての行にアンカーをつけると #IVB を作らないので、
#    teraterm.hhp には書かない
#  - HTML に id="top" はないので、chmcmd は
#    "Error: Anchor ... undefined" を表示する (CHM は生成される)
#
# chmcmd の注意
#  - [ALIAS] で同じリンク先を指す名前が複数あると、chmcmd は2つ目以降を
#    捨て、その名前に番号があるとエラーで終了する
#    リンク先が同じ名前は、hhp と helpid.h で1つにまとめること
#  - [ALIAS] のページが [FILES] にないと、chmcmd は異常終了する
#

use strict;
use warnings;

if (!(@ARGV == 2 || (@ARGV == 4 && $ARGV[2] eq '--run'))) {
	print STDERR "Usage: perl $0 in.hhp out.hhp [--run chmcmd]\n";
	exit(1);
}
my ($in_hhp, $out_hhp, undef, $chmcmd) = @ARGV;

# ファイルの文字コードは変換しない (hhp は Shift_JIS)
open(my $in, '<:raw', $in_hhp) or die "$0: can not open $in_hhp: $!\n";
open(my $out, '>:raw', $out_hhp) or die "$0: can not open $out_hhp: $!\n";
my $section = '';
while (my $line = <$in>) {
	$line =~ s/[\r\n]+$//;
	if ($line =~ /^\[(.+)\]\s*$/) {
		$section = uc($1);
	} elsif ($section eq 'ALIAS' && $line =~ /^[^;=\s]+\s*=\s*[^#]+?\s*$/) {
		$line =~ s/\s*$/#top/;
	}
	print $out "$line\r\n";
}
close($in);
close($out);

if (!defined($chmcmd)) {
	exit(0);
}

# chmcmd を実行する
open(my $pipe, '-|', "\"$chmcmd\" \"$out_hhp\" 2>&1")
	or die "$0: can not run $chmcmd: $!\n";
my $suppressed = 0;
while (my $line = <$pipe>) {
	if ($line =~ /^Error: Anchor \S+#top(_\d+)? undefined/) {
		$suppressed++;
		next;
	}
	print $line;
}
close($pipe);
my $status = $? >> 8;
if ($suppressed > 0) {
	print "Note: $suppressed \"Anchor ...#top undefined\" messages suppressed\n";
}
exit($status);
