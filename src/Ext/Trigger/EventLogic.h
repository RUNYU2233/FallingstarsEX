// ---------------------------------------------------------------------------
// EventLogic —— 事件级布尔表达式（"A and B or C"）
//
// 引擎的 TriggerClass::RegisterEvent（0x7264C0）把"本遍事件是否全部成立"压在
// 入口栈上的一个字节里，只有一个 AND 语义，没有任何 OR 分支。要表达
// "(A 且 B) 或 C" 只能在引擎算完之后，用我们自己的结论覆盖那个字节 ——
// 覆盖点与机制见 Body.cpp 的 Hook EventOR_FlagAfterLoop。
//
// 本文件只做两件事：把表达式串解析成 RPN 指令表，以及用事件掩码求值。
// 不含任何引擎调用，可单独测试。
//
// 语法（关键字大小写不敏感，运算符两侧空格可有可无）：
//
//     1 and 2 or 3        等价于 (1 and 2) or 3      ← and 优先级高于 or
//     1 & (2 | 3)         符号写法
//     !1 or 2             取反
//
// 序号从 1 开始，对应触发器事件列表里显示的顺序；越界序号恒为假。
// 表达式非法时调用方应回退到引擎默认语义（全部成立），不要猜。
// ---------------------------------------------------------------------------
#pragma once

#include <vector>

namespace FS
{
	namespace EventLogic
	{
		/// <summary>RPN 指令：>=0 是事件序号(0 基)，<0 是运算符。</summary>
		enum : int
		{
			OpNot = -1,
			OpAnd = -2,
			OpOr = -3,
		};

		struct Expr
		{
			std::vector<int> Code;
			bool Valid = false;

			/// <summary>表达式里出现过的最大事件序号(1 基)，用于配日志。</summary>
			int MaxIndex = 0;
		};

		namespace Detail
		{
			inline bool IsSpace(char c)
			{
				return c == ' ' || c == '\t';
			}

			inline char Lower(char c)
			{
				return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
			}

			/// <summary>在 p 处匹配一个整词（前置已跳空格），成功则前进。</summary>
			inline bool MatchWord(const char*& p, const char* word)
			{
				const char* q = p;
				const char* w = word;

				while (*w)
				{
					if (Lower(*q) != *w)
						return false;

					++q;
					++w;
				}

				// 整词边界：后面不能紧跟字母/数字，避免 "andy" 被当成 "and"
				if ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || (*q >= '0' && *q <= '9'))
					return false;

				p = q;
				return true;
			}

			/// <summary>
			/// 递归下降解析器。直接产出 RPN，不需要运算符栈。
			/// 解析失败置 Ok = false，Run 返回 false。
			/// </summary>
			class Parser
			{
			public:
				explicit Parser(const char* text) : p(text) { }

				bool Run(std::vector<int>& code, int& maxIndex)
				{
					m_code = &code;
					m_code->clear();
					maxIndex = 0;

					if (!p)
						return false;

					Skip();
					if (!ParseOr())
						return false;

					Skip();
					if (*p != '\0' || m_code->empty())
						return false;

					maxIndex = m_maxIndex;
					return true;
				}

			private:
				void Skip()
				{
					while (IsSpace(*p))
						++p;
				}

				bool Emit(int instr)
				{
					if (m_code->size() >= 64)
						return false;

					m_code->push_back(instr);
					return true;
				}

				/// or := and ( ('or' | '|' | '||') and )*
				bool ParseOr()
				{
					if (!ParseAnd())
						return false;

					for (;;)
					{
						Skip();

						if (*p == '|')
						{
							++p;
							if (*p == '|')
								++p;
						}
						else if (MatchWord(p, "or"))
						{
						}
						else
						{
							return true;
						}

						if (!ParseAnd() || !Emit(OpOr))
							return false;
					}
				}

				/// and := unary ( ('and' | '&' | '&&') unary )*
				bool ParseAnd()
				{
					if (!ParseUnary())
						return false;

					for (;;)
					{
						Skip();

						if (*p == '&')
						{
							++p;
							if (*p == '&')
								++p;
						}
						else if (MatchWord(p, "and"))
						{
						}
						else
						{
							return true;
						}

						if (!ParseUnary() || !Emit(OpAnd))
							return false;
					}
				}

				/// unary := ('!' | 'not') unary | '(' or ')' | 序号
				bool ParseUnary()
				{
					Skip();

					if (*p == '!')
					{
						++p;
						return ParseUnary() && Emit(OpNot);
					}

					if (MatchWord(p, "not"))
						return ParseUnary() && Emit(OpNot);

					if (*p == '(')
					{
						++p;
						if (!ParseOr())
							return false;

						Skip();
						if (*p != ')')
							return false;

						++p;
						return true;
					}

					int value = 0;
					int digits = 0;

					while (*p >= '0' && *p <= '9')
					{
						value = value * 10 + (*p - '0');
						++p;
						++digits;

						if (digits > 3)
							return false;
					}

					if (digits == 0 || value <= 0)
						return false;

					if (value > m_maxIndex)
						m_maxIndex = value;

					return Emit(value - 1);
				}

				const char* p;
				std::vector<int>* m_code = nullptr;
				int m_maxIndex = 0;
			};
		} // namespace Detail

		/// <summary>解析表达式串。失败返回 false，此时不要使用 out。</summary>
		inline bool Parse(const char* text, Expr& out)
		{
			out.Code.clear();
			out.Valid = false;
			out.MaxIndex = 0;

			Detail::Parser parser(text);
			if (!parser.Run(out.Code, out.MaxIndex))
				return false;

			out.Valid = true;
			return true;
		}

		/// <summary>
		/// 用事件掩码求值。mask 的第 i 位 = 第 i 个事件本遍成立。
		/// 表达式中引用了超出掩码的序号时，该序号按"假"处理。
		/// </summary>
		inline bool Eval(const Expr& e, unsigned int mask, bool& result)
		{
			if (!e.Valid)
				return false;

			int stack[64];
			int sp = 0;

			for (int instr : e.Code)
			{
				if (instr >= 0)
				{
					if (sp >= 64)
						return false;

					const bool held = (instr < 32) && ((mask & (1u << instr)) != 0);
					stack[sp++] = held ? 1 : 0;
				}
				else if (instr == OpNot)
				{
					if (sp < 1)
						return false;

					stack[sp - 1] = stack[sp - 1] ? 0 : 1;
				}
				else
				{
					if (sp < 2)
						return false;

					const int b = stack[--sp];
					const int a = stack[sp - 1];

					stack[sp - 1] = (instr == OpAnd) ? ((a && b) ? 1 : 0) : ((a || b) ? 1 : 0);
				}
			}

			if (sp != 1)
				return false;

			result = (stack[0] != 0);
			return true;
		}

	} // namespace EventLogic
} // namespace FS
