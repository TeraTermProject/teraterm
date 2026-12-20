#include <chrono>
#include <climits>
#include <string>
#include <locale.h>
#include <stdio.h>
#include <windows.h>
#include <gtest/gtest.h>
#include "asprintf.h"
#include "win32helper.h"
#include "inifile_com.h"

/**
 *	プログラム全体の初期化
 *	すべてのテストの前に1回だけ SetUp() が呼ばれる
 */
class GlobalEnvironment : public ::testing::Environment {
public:
	void SetUp() override
	{
		// wprintf() で日本語などを表示できるようにする
		setlocale(LC_ALL, "");
	}
};

static ::testing::Environment *const global_environment =
	::testing::AddGlobalTestEnvironment(new GlobalEnvironment);

/**
 *	テストごとにカレントフォルダへ ini ファイルを用意する
 *	ファイル名は "inifile_com_test_(テスト名).ini"
 */
class IniFileTest : public ::testing::Test {
protected:
	std::wstring filename;

	/**
	 *	ini ファイルのフルパスを作る
	 *
	 *	@param	test_name	テスト名
	 *	@return	フルパス
	 *			エラーのとき空文字列
	 */
	static std::wstring CreateIniPath(const char *test_name)
	{
		wchar_t *ini_name;
		aswprintf(&ini_name, L"inifile_com_test_%hs.ini", test_name);
		if (ini_name == NULL) {
			return L"";
		}
		// 相対パスなので、カレントフォルダからのフルパスになる
		wchar_t *fullpath;
		hGetFullPathNameW(ini_name, &fullpath, NULL);
		free(ini_name);
		if (fullpath == NULL) {
			return L"";
		}
		std::wstring r = fullpath;
		free(fullpath);
		return r;
	}

	// 最初のテストの前に1回だけ実行
	static void SetUpTestSuite()
	{
		wchar_t *dir;
		hGetCurrentDirectoryW(&dir);
		const std::wstring ini = CreateIniPath("(test name)");
		wprintf(L"current folder: %s\n", dir != NULL ? dir : L"(error)");
		wprintf(L"ini file      : %s\n", ini.c_str());
		free(dir);
	}

	void SetUp() override
	{
		const ::testing::TestInfo *info =
			::testing::UnitTest::GetInstance()->current_test_info();
		filename = CreateIniPath(info->name());
		ASSERT_FALSE(filename.empty());

		// ファイルがあれば消す (前回の実行で残っていることがある)
		DeleteFileW(filename.c_str());
	}

	void TearDown() override
	{
		SetReadOnly(false);
		DeleteFileW(filename.c_str());
	}

	bool Exists() const
	{
		return GetFileAttributesW(filename.c_str()) !=
			INVALID_FILE_ATTRIBUTES;
	}

	// 読み取り専用にすると WritePrivateProfileStringW() が失敗する
	// 書き込みが行われなかったことの確認に使う
	void SetReadOnly(bool on)
	{
		SetFileAttributesW(
			filename.c_str(),
			on ? FILE_ATTRIBUTE_READONLY : FILE_ATTRIBUTE_NORMAL);
	}

	BOOL Write(const wchar_t *app, const wchar_t *key, const wchar_t *str)
	{
		return WritePrivateProfileStringWifNeeded(
			app, key, str, filename.c_str());
	}

	// キーがないときは "<none>" を返す
	std::wstring Read(const wchar_t *app, const wchar_t *key)
	{
		wchar_t *str = NULL;
		hGetPrivateProfileStringW(
			app, key, L"<none>", filename.c_str(), &str);
		std::wstring r = str != NULL ? str : L"";
		free(str);
		return r;
	}
};

// ファイルがないとき、ファイルを作ってキーを書き込む
TEST_F(IniFileTest, NewFile)
{
	ASSERT_FALSE(Exists());
	EXPECT_TRUE(Write(L"APP", L"KEY", L"VALUE"));
	EXPECT_TRUE(Exists());
	EXPECT_EQ(L"VALUE", Read(L"APP", L"KEY"));
}

// ファイルがあってキーがないとき、キーを追加する
TEST_F(IniFileTest, AddKey)
{
	ASSERT_TRUE(Write(L"APP", L"KEY1", L"VALUE1"));
	EXPECT_TRUE(Write(L"APP", L"KEY2", L"VALUE2"));
	EXPECT_TRUE(Write(L"APP2", L"KEY1", L"VALUE3"));
	EXPECT_EQ(L"VALUE1", Read(L"APP", L"KEY1"));
	EXPECT_EQ(L"VALUE2", Read(L"APP", L"KEY2"));
	EXPECT_EQ(L"VALUE3", Read(L"APP2", L"KEY1"));
}

// 値が違うとき、書き込む
TEST_F(IniFileTest, Update)
{
	ASSERT_TRUE(Write(L"APP", L"KEY", L"VALUE1"));
	EXPECT_TRUE(Write(L"APP", L"KEY", L"VALUE2"));
	EXPECT_EQ(L"VALUE2", Read(L"APP", L"KEY"));
}

// 値が同じとき、書き込まない
TEST_F(IniFileTest, SameValueIsNotWritten)
{
	ASSERT_TRUE(Write(L"APP", L"KEY", L"VALUE"));
	SetReadOnly(true);
	// 読み取り専用のファイルには書き込めないことを確認しておく
	ASSERT_FALSE(WritePrivateProfileStringW(
		L"APP", L"KEY", L"OTHER", filename.c_str()));

	EXPECT_TRUE(Write(L"APP", L"KEY", L"VALUE"));
	EXPECT_EQ(L"VALUE", Read(L"APP", L"KEY"));
}

/**
 *	実行速度の計測
 *	キーを順に書き込む、count 回書き込むか limit_ms を過ぎたら終わる
 *
 *	@param	use_if_needed	TRUE	WritePrivateProfileStringWifNeeded()
 *							FALSE	WritePrivateProfileStringW()
 *	@param	shift			値をずらす量
 *	@param	count			[in]	書き込む回数の上限
 *							[out]	書き込んだ回数
 *	@param	limit_ms		時間の上限(ms)、0 のとき上限なし
 *	@return	かかった時間(ms)
 */
static long long WriteAll(const wchar_t *filename, BOOL use_if_needed,
						  int shift, int *count, long long limit_ms)
{
	const auto start = std::chrono::steady_clock::now();
	long long ms = 0;
	int i;
	for (i = 0; i < *count; i++) {
		wchar_t *app = NULL;
		wchar_t *key = NULL;
		wchar_t *value = NULL;
		aswprintf(&app, L"APP%d", i);
		aswprintf(&key, L"KEY%d", i);
		aswprintf(&value, L"VALUE%d", i + shift);
		BOOL r;
		if (use_if_needed) {
			r = WritePrivateProfileStringWifNeeded(app, key, value, filename);
		}
		else {
			r = WritePrivateProfileStringW(app, key, value, filename);
		}
		EXPECT_TRUE(r) << "i=" << i << " error=" << GetLastError();
		free(app);
		free(key);
		free(value);

		const auto elapsed = std::chrono::steady_clock::now() - start;
		ms = std::chrono::duration_cast<std::chrono::milliseconds>(
			elapsed).count();
		if (limit_ms != 0 && ms >= limit_ms) {
			i++;
			break;
		}
	}
	*count = i;

	printf(".");
	fflush(stdout);

	return ms;
}

/**
 *	add, same, update の順に計測する
 *		add		ファイルがない状態から書き込む
 *		same	add と同じ値を書き込む
 *		update	add と違う値を書き込む
 *
 *	@param	filename		ini ファイル、あれば消してから計測する
 *	@param	use_if_needed	WriteAll() と同じ
 *	@param	count			書き込む回数
 *	@param	ms				[out] かかった時間(ms)
 *							add, same, update の順
 */
static void MeasureAll(const wchar_t *filename, BOOL use_if_needed,
					   int count, long long ms[3])
{
	DeleteFileW(filename);
	ms[0] = WriteAll(filename, use_if_needed, 0, &count, 0);
	ms[1] = WriteAll(filename, use_if_needed, 0, &count, 0);
	ms[2] = WriteAll(filename, use_if_needed, 1, &count, 0);
}

/**
 *	計測の結果を表示する
 *	各回の時間と、いちばん短い時間を並べる
 *
 *	@param	name		関数名
 *	@param	ms			MeasureAll() で計測した時間(ms)
 *	@param	rounds		計測した回数
 *	@param	same_note	same の説明
 */
static void PrintResult(const char *name, const long long (*ms)[3],
						int rounds, const char *same_note)
{
	const char *const labels[3] = {"add   ", "same  ", "update"};
	const char *const notes[3] = {"no file", same_note, "all write"};

	printf("%s\n", name);
	printf("  %-18s", "");
	for (int r = 0; r < rounds; r++) {
		printf(" %6d", r + 1);
	}
	printf("    min\n");
	for (int i = 0; i < 3; i++) {
		char note[32];
		snprintf(note, sizeof(note), "(%s)", notes[i]);
		printf("  %s %-11s", labels[i], note);
		long long min_ms = ms[0][i];
		for (int r = 0; r < rounds; r++) {
			printf(" %6lld", ms[r][i]);
			if (ms[r][i] < min_ms) {
				min_ms = ms[r][i];
			}
		}
		printf(" %6lld ms\n", min_ms);
	}
}

TEST_F(IniFileTest, Performance)
{
	const wchar_t *f = filename.c_str();
	// 書き込む回数を決めるための時間(ms)
	const long long measure_ms = 3 * 1000;
	// 計測をくり返す回数
	const int rounds = 3;

	// 書き込む回数を決める
	//   WritePrivateProfileStringW() で、ファイルがない状態から
	//   measure_ms の間に書き込めた回数にする
	ASSERT_FALSE(Exists());
	int count = INT_MAX;
	WriteAll(f, FALSE, 0, &count, measure_ms);
	ASSERT_GT(count, 0);

	// 2つの関数を同じ条件で、くり返し計測する
	//   計測する順序の影響を減らすため、回ごとに順序を入れ替える
	long long api[rounds][3];
	long long needed[rounds][3];
	for (int r = 0; r < rounds; r++) {
		if (r % 2 == 0) {
			MeasureAll(f, FALSE, count, api[r]);
			MeasureAll(f, TRUE, count, needed[r]);
		}
		else {
			MeasureAll(f, TRUE, count, needed[r]);
			MeasureAll(f, FALSE, count, api[r]);
		}
	}

	printf("\n");
	printf("count %d\n", count);
	PrintResult("WritePrivateProfileStringW()", api, rounds, "all write");
	PrintResult("WritePrivateProfileStringWifNeeded()", needed, rounds,
				"no write");

	// 最初と最後のキーを確認する
	wchar_t *app = NULL;
	wchar_t *key = NULL;
	wchar_t *value = NULL;
	aswprintf(&app, L"APP%d", count - 1);
	aswprintf(&key, L"KEY%d", count - 1);
	aswprintf(&value, L"VALUE%d", count);
	EXPECT_EQ(L"VALUE1", Read(L"APP0", L"KEY0"));
	EXPECT_EQ(value, Read(app, key));
	free(app);
	free(key);
	free(value);
}
